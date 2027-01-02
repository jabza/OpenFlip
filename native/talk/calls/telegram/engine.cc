// Telegram's call engine for openflip-calls. It is in C++, and this is all of it that
// the rest sees. tgcalls only knows calls with a video source of its platform, so the
// platform here is one whose camera is whatever the rest hands in.
#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "api/video/i420_buffer.h"
#include "api/video/video_frame.h"
#include "api/video/video_sink_interface.h"
#include "api/video_codecs/video_decoder_factory_template.h"
#include "api/video_codecs/video_decoder_factory_template_libvpx_vp8_adapter.h"
#include "api/video_codecs/video_encoder_factory_template.h"
#include "api/video_codecs/video_encoder_factory_template_libvpx_vp8_adapter.h"
#include "api/video/adapted_video_track_source.h"
#include "rffi/src/audio_device.h"
#include "rtc_base/ref_counted_object.h"
#include "rtc_base/time_utils.h"

#include "tgcalls/tgcalls/Instance.h"
#include "tgcalls/tgcalls/StaticThreads.h"
#include "tgcalls/tgcalls/VideoCaptureInterface.h"
#include "tgcalls/tgcalls/VideoCapturerInterface.h"
#include "tgcalls/tgcalls/platform/PlatformInterface.h"
#include "tgcalls/tgcalls/v2/InstanceV2ReferenceImpl.h"

namespace webrtc { extern bool openflip_telegram; }

namespace {

// The camera, as the engine sees it. It opens a new one whenever pictures are to go out.
class Camera : public webrtc::AdaptedVideoTrackSource {
 public:
  Camera() : AdaptedVideoTrackSource(2) {}
  void Push(const webrtc::VideoFrame& frame) { OnFrame(frame); }
  bool is_screencast() const override { return false; }
  std::optional<bool> needs_denoising() const override { return false; }
  SourceState state() const override { return kLive; }
  bool remote() const override { return false; }
};
std::mutex camera_lock;
webrtc::scoped_refptr<Camera> camera;

class Capturer : public tgcalls::VideoCapturerInterface {
 public:
  void setState(tgcalls::VideoState) override {}
  void setPreferredCaptureAspectRatio(float) override {}
  void setUncroppedOutput(std::shared_ptr<webrtc::VideoSinkInterface<webrtc::VideoFrame>>) override {}
  int getRotation() override { return 0; }
};

// VP8 is the one kind of video that every phone has and that this one can do without help.
class Platform : public tgcalls::PlatformInterface {
 public:
  std::unique_ptr<webrtc::VideoEncoderFactory> makeVideoEncoderFactory(bool, bool) override { return std::make_unique<webrtc::VideoEncoderFactoryTemplate<webrtc::LibvpxVp8EncoderTemplateAdapter>>(); }
  std::unique_ptr<webrtc::VideoDecoderFactory> makeVideoDecoderFactory() override { return std::make_unique<webrtc::VideoDecoderFactoryTemplate<webrtc::LibvpxVp8DecoderTemplateAdapter>>(); }
  bool supportsEncoding(const std::string& name) override { return name == "VP8"; }
  webrtc::scoped_refptr<webrtc::VideoTrackSourceInterface> makeVideoSource(webrtc::Thread*, webrtc::Thread*) override {
    std::lock_guard<std::mutex> lock(camera_lock);
    camera = webrtc::make_ref_counted<Camera>();
    return camera;
  }
  void adaptVideoSource(webrtc::scoped_refptr<webrtc::VideoTrackSourceInterface>, int, int, int) override {}
  std::unique_ptr<tgcalls::VideoCapturerInterface> makeVideoCapturer(webrtc::scoped_refptr<webrtc::VideoTrackSourceInterface>, std::string,
      std::function<void(tgcalls::VideoState)>, std::function<void(tgcalls::PlatformCaptureInfo)>, std::shared_ptr<tgcalls::PlatformContext>,
      std::pair<int, int>& size) override {
    size = {240, 320};
    return std::make_unique<Capturer>();
  }
};

}  // namespace

std::unique_ptr<tgcalls::PlatformInterface> tgcalls::CreatePlatformInterface() { return std::make_unique<Platform>(); }

extern "C" {

// All of these stay in sync with src/telegram.rs. Every call back may come from any thread.
struct TelegramServer { uint8_t id; bool turn, tcp; uint16_t port; const char *host, *user, *password; };
struct TelegramCall {
  void* self;
  void (*state)(void* self, int state);               // 2 talks, 3 failed, 4 lost touch
  void (*media)(void* self, bool muted, bool camera); // the other side's
  void (*signal)(void* self, const uint8_t* data, size_t size);
  void (*frame)(void* self, const uint8_t* i420, int width, int height);
  void *sound, *sound_calls;
  const uint8_t* key;  // 256 bytes
  bool outgoing, p2p, little;
  double connect_timeout, packet_timeout;
  const char *version, *custom;
  const TelegramServer* servers;
  size_t server_count;
};

struct Telegram : webrtc::VideoSinkInterface<webrtc::VideoFrame> {
  TelegramCall call;
  std::unique_ptr<tgcalls::Instance> engine;
  std::shared_ptr<tgcalls::VideoCaptureInterface> capture;
  void OnFrame(const webrtc::VideoFrame& frame) override {
    webrtc::scoped_refptr<webrtc::I420BufferInterface> from = frame.video_frame_buffer()->ToI420();
    if (!from) return;
    if (frame.rotation() != webrtc::kVideoRotation_0) from = webrtc::I420Buffer::Rotate(*from, frame.rotation());
    const int w = from->width() & ~1, h = from->height() & ~1;
    std::vector<uint8_t> all(static_cast<size_t>(w) * h * 3 / 2);
    uint8_t* to = all.data();
    auto plane = [&to](const uint8_t* rows, int stride, int width, int height) { for (int y = 0; y < height; ++y, to += width) memcpy(to, rows + y * stride, width); };
    plane(from->DataY(), from->StrideY(), w, h);
    plane(from->DataU(), from->StrideU(), w / 2, h / 2);
    plane(from->DataV(), from->StrideV(), w / 2, h / 2);
    call.frame(call.self, all.data(), w, h);
  }
};

// Each of its versions, the best one first, and a NULL at the end
const char* const* openflip_telegram_versions() { static const char* const all[] = {"11.0.0", "10.0.0", nullptr}; return all; }
int openflip_telegram_layer() { return tgcalls::InstanceV2ReferenceImpl::GetConnectionMaxLayer(); }

std::shared_ptr<Telegram>* openflip_telegram_start(const TelegramCall* c) {
  webrtc::openflip_telegram = true;  // Signal's WebRTC leaves out what Signal does without.
  auto t = std::make_shared<Telegram>();
  t->call = *c;
  const TelegramCall call = *c;
  auto key = std::make_shared<std::array<uint8_t, tgcalls::EncryptionKey::kSize>>();
  memcpy(key->data(), call.key, key->size());
  std::vector<tgcalls::RtcServer> servers;
  for (size_t i = 0; i < call.server_count; ++i) {
    const TelegramServer& s = call.servers[i];
    servers.push_back({.id = s.id, .host = s.host, .port = s.port, .login = s.user, .password = s.password, .isTurn = s.turn, .isTcp = s.tcp});
  }
  tgcalls::Descriptor d{
      .version = call.version,
      .config = {.initializationTimeout = call.connect_timeout, .receiveTimeout = call.packet_timeout, .dataSaving = call.little ? tgcalls::DataSaving::Always : tgcalls::DataSaving::Never,
                 .enableP2P = call.p2p, .allowTCP = true, .enableAEC = true, .enableNS = true, .enableAGC = true, .maxApiLayer = openflip_telegram_layer(), .customParameters = call.custom},
      .rtcServers = std::move(servers),
      .initialNetworkType = call.little ? tgcalls::NetworkType::Lte : tgcalls::NetworkType::WiFi,
      .encryptionKey = tgcalls::EncryptionKey(key, call.outgoing),
      .stateUpdated = [call](tgcalls::State s) { call.state(call.self, static_cast<int>(s)); },
      .remoteMediaStateUpdated = [call](tgcalls::AudioState a, tgcalls::VideoState v) { call.media(call.self, a == tgcalls::AudioState::Muted, v == tgcalls::VideoState::Active); },
      .signalingDataEmitted = [call](const std::vector<uint8_t>& data) { call.signal(call.self, data.data(), data.size()); },
      .createAudioDeviceModule = [call](webrtc::TaskQueueFactory*) -> webrtc::scoped_refptr<webrtc::AudioDeviceModule> {
        return webrtc::rffi::RingRTCAudioDeviceModule::Create(call.sound, static_cast<const AudioDeviceCallbacks*>(call.sound_calls));
      },
  };
  t->engine = std::make_unique<tgcalls::InstanceV2ReferenceImpl>(std::move(d));
  webrtc::LogMessage::LogToDebug(webrtc::LS_NONE);  // It put words together that nobody reads.
  t->engine->setIncomingVideoOutput(std::weak_ptr<webrtc::VideoSinkInterface<webrtc::VideoFrame>>(t));
  return new std::shared_ptr<Telegram>(std::move(t));
}
void openflip_telegram_hear(std::shared_ptr<Telegram>* t, const uint8_t* data, size_t size) { (*t)->engine->receiveSignalingData(std::vector<uint8_t>(data, data + size)); }
void openflip_telegram_mute(std::shared_ptr<Telegram>* t, bool on) { (*t)->engine->setMuteMicrophone(on); }
void openflip_telegram_camera(std::shared_ptr<Telegram>* t, bool on) {
  (*t)->capture = on ? tgcalls::VideoCaptureInterface::Create(tgcalls::StaticThreads::getThreads()) : nullptr;
  if (on) (*t)->capture->setState(tgcalls::VideoState::Active);
  (*t)->engine->setVideoCapture((*t)->capture);
  if (!on) { std::lock_guard<std::mutex> lock(camera_lock); camera = nullptr; }
}
void openflip_telegram_push(const uint8_t* i420, int w, int h) {
  webrtc::scoped_refptr<Camera> to;
  { std::lock_guard<std::mutex> lock(camera_lock); to = camera; }
  if (!to) return;
  auto buffer = webrtc::I420Buffer::Copy(w, h, i420, w, i420 + w * h, w / 2, i420 + w * h * 5 / 4, w / 2);
  to->Push(webrtc::VideoFrame::Builder().set_video_frame_buffer(buffer).set_timestamp_us(webrtc::TimeMicros()).build());
}

}  // extern "C"
