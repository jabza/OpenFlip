//! Calls of Signal, by RingRTC, its own engine
use crate::Voice;
use crate::carry::{Bytes, Order, Over, Part, Server, Word};
use crate::picture::{Eye, Show};
use anyhow::Result;
use ringrtc::common::{CallConfig, CallEndReason, CallId, CallMediaType, DataMode};
use ringrtc::core::call_manager::CallManager;
use ringrtc::core::endpoint::{IceConfig, LocalMedia};
use ringrtc::core::{group_call, signaling};
use ringrtc::lite::http;
use ringrtc::lite::sfu::{DemuxId, UserId};
use ringrtc::native::{CallState, CallStateHandler, GroupUpdate, GroupUpdateHandler, NativeCallContext, NativePlatform, SignalingSender};
use ringrtc::webrtc::media::{AudioTrack, VideoFrame, VideoSink, VideoSource, VideoTrack};
use ringrtc::webrtc::peer_connection::AudioLevel;
use ringrtc::webrtc::peer_connection_factory::{AudioConfig, IceServer, IceServers, PeerConnectionFactory};
use ringrtc::webrtc::peer_connection_observer::NetworkRoute;
use std::collections::{HashMap, HashSet};
use std::sync::{Arc, mpsc};
use std::time::Duration;

/// From the engine's threads to ours
pub enum Event { State(CallId, CallState), Sent(CallId) }

pub struct Signal {
    voice: Voice,
    calls: CallManager<NativePlatform>,
    sound: AudioTrack, video: VideoTrack, source: VideoSource,
    theirs: Arc<Show>, own: Arc<Show>, eye: Option<Eye>,
    ways: Option<(IceConfig, CallConfig)>,
    waits: Option<CallId>,     // for that
    now: Option<CallId>,
    coming: bool, with_video: bool, muted: bool, camera: bool,
}

/// What the engine calls back. It only passes things on.
#[derive(Clone)]
struct Ear { voice: Voice, to: mpsc::Sender<crate::Event>, theirs: Arc<Show> }

impl Signal {
    pub fn new(voice: Voice, to: mpsc::Sender<crate::Event>) -> Result<Signal> {
        ringrtc::webrtc::logging::set_logger(log::LevelFilter::Off);
        let mut factory = PeerConnectionFactory::new(&AudioConfig::default(), false, "", None)?;
        let theirs = Arc::new(Show::new(voice.clone(), false));
        let ear = Ear { voice: voice.clone(), to, theirs: theirs.clone() };
        let platform = NativePlatform::new(Box::new(ear.clone()), false, Box::new(ear.clone()), Box::new(ear.clone()));
        let sound = factory.create_outgoing_audio_track()?;
        let source = factory.create_outgoing_video_source()?;
        let video = factory.create_outgoing_video_track(&source)?;
        video.set_enabled(false);
        let calls = CallManager::new(platform, http::DelegatingClient::new(ear), factory, None)?;
        let own = Arc::new(Show::new(voice.clone(), true));
        Ok(Signal { voice, calls, sound, video, source, theirs, own, eye: None, ways: None, waits: None, now: None, coming: false, with_video: false, muted: false, camera: false })
    }

    pub fn order(&mut self, order: Order) -> Result<()> {
        match order {
            Order::Ways { servers, relayed, little } => {
                let servers = servers.into_iter().map(|Server { user, password, host, urls }| IceServer::new(user, password, host, urls)).collect();
                // A large picture would be too much for the phone's processor, and its screen shows less anyway.
                let config = CallConfig { data_mode: if little { DataMode::Low } else { DataMode::Custom { max_bitrate: ringrtc::common::units::DataRate::from_kbps(600), max_group_call_receive_rate: ringrtc::common::units::DataRate::from_kbps(600) } }, enable_vp9_encode: false, enable_vp9_decode: false, ..CallConfig::default() };
                self.ways = Some((IceConfig { hide_ip: relayed, ice_servers: IceServers::new(servers) }, config));
                if let Some(id) = self.waits.take() { self.proceed(id); }
            }
            Order::Dial { who, id, video } => {
                (self.with_video, self.coming) = (video, false);
                self.now = Some(CallId::new(id));
                self.calls.create_outgoing_call(who, CallId::new(id), if video { CallMediaType::Video } else { CallMediaType::Audio }, 1);
            }
            Order::Hear { who, id, device, part, theirs, mine, age } => self.hear(who, CallId::new(id), device, part, theirs.0, mine.0, age)?,
            Order::Told { id, fine } => if fine { self.calls.message_sent(CallId::new(id)) } else { self.calls.message_send_failure(CallId::new(id)) },
            Order::PickUp => if let Some(id) = self.now { self.calls.accept_call(id); },
            Order::HangUp => self.calls.hangup(),
            Order::Mute(on) => { self.muted = on; self.sound.set_enabled(!on); self.status(); }
            Order::Camera(on) => {
                // One that opens anew mustn't meet itself.
                self.eye = None;
                if on { let source = self.source.clone(); self.eye = Some(Eye::open(self.voice.clone(), self.own.clone(), move |yuv, w, h| source.push_frame(crate::picture::frame(yuv, w, h)))); }
                self.camera = on;
                self.video.set_enabled(on);
                self.status();
            }
            Order::Begin { .. } | Order::Signal(_) | Order::Rings(_) => {}
        }
        Ok(())
    }

    fn hear(&mut self, who: String, id: CallId, device: u32, part: Part, theirs: Vec<u8>, mine: Vec<u8>, age: u64) -> Result<()> {
        use signaling::*;
        match part {
            Part::Offer { video, opaque } => {
                let offer = Offer::new(if video { CallMediaType::Video } else { CallMediaType::Audio }, opaque.0)?;
                self.calls.received_offer(who, id, ReceivedOffer { offer, age: Duration::from_secs(age), sender_device_id: device, receiver_device_id: 1, sender_identity_key: theirs, receiver_identity_key: mine });
            }
            Part::Answer { opaque } => self.calls.received_answer(who, id, ReceivedAnswer { answer: Answer::new(opaque.0)?, sender_device_id: device, sender_identity_key: theirs, receiver_identity_key: mine }),
            Part::Ice(list) => self.calls.received_ice(who, id, ReceivedIce { ice: Ice { candidates: list.into_iter().map(|c| IceCandidate::new(c.0)).collect() }, sender_device_id: device }),
            Part::Hangup { kind, device: about } => {
                let Some(kind) = HangupType::from_i32(kind) else { return Ok(()) };
                self.calls.received_hangup(who, id, ReceivedHangup { hangup: Hangup::from_type_and_device_id(kind, about), sender_device_id: device });
            }
            Part::Busy => self.calls.received_busy(who, id, ReceivedBusy { sender_device_id: device }),
        }
        Ok(())
    }

    fn proceed(&mut self, id: CallId) {
        let Some((ice, config)) = self.ways.clone() else { self.waits = Some(id); return };
        let media = LocalMedia { outgoing_audio_track: self.sound.clone(), outgoing_video_track: Some(self.video.clone()) };
        self.calls.proceed(id, NativeCallContext, config, None, media, ice, Some(Box::new(Sink(self.theirs.clone()))));
    }

    /// Tells the other side whether there is a voice and a picture.
    fn status(&mut self) {
        if let Ok(mut c) = self.calls.active_connection() {
            let _ = c.update_sender_status(signaling::SenderStatus { audio_enabled: Some(!self.muted), video_enabled: Some(self.camera), ..Default::default() });
        }
    }

    pub fn event(&mut self, event: Event) -> Result<()> {
        match event {
            Event::Sent(id) => self.calls.message_sent(id),
            Event::State(id, state) => {
                let mine = self.now == Some(id);
                match state {
                    CallState::Incoming(kind) => { self.now = Some(id); self.with_video = kind == CallMediaType::Video; self.proceed(id); self.coming = true; }
                    CallState::Outgoing(_) => self.proceed(id),
                    CallState::Ringing if mine => self.voice.say(&if self.coming { Word::Rings { video: self.with_video } } else { Word::RingsThere }),
                    CallState::Connected if mine => { self.status(); self.voice.say(&Word::Talks); }
                    CallState::Connecting if mine => self.voice.say(&Word::LostTouch),
                    // Both called each other at once. This one gives way, and the other one rings.
                    CallState::Ended(CallEndReason::RemoteGlare, _) if mine => {}
                    CallState::Ended(why, _) if mine || self.now.is_none() => self.voice.say(&Word::Over(over(why))),
                    CallState::Rejected(_) if self.now.is_none() => self.voice.say(&Word::Over(Over::Failed)),
                    CallState::Concluded if mine => { self.now = None; }
                    _ => {}
                }
            }
        }
        Ok(())
    }

    pub fn end(&mut self) { self.eye = None; let _ = self.calls.close(); }
}

fn over(why: CallEndReason) -> Over {
    use CallEndReason::*;
    match why {
        RemoteBusy | RemoteHangupBusy => Over::Busy,
        RemoteHangupDeclined => Over::Declined,
        Timeout => Over::Unanswered,
        RemoteHangupNeedPermission => Over::NotAllowed,
        InternalFailure | SignalingFailure | ConnectionFailure => Over::Failed,
        _ => Over::HungUp,
    }
}

impl SignalingSender for Ear {
    fn send_signaling(&self, who: &str, id: CallId, device: Option<u32>, message: signaling::Message) -> Result<()> {
        let part = match message {
            signaling::Message::Offer(o) => Part::Offer { video: o.call_media_type == CallMediaType::Video, opaque: Bytes(o.opaque) },
            signaling::Message::Answer(a) => Part::Answer { opaque: Bytes(a.opaque) },
            signaling::Message::Ice(i) => Part::Ice(i.candidates.into_iter().map(|c| Bytes(c.opaque)).collect()),
            signaling::Message::Hangup(h) => { let (kind, device) = h.to_type_and_device_id(); Part::Hangup { kind: kind as i32, device: device.unwrap_or(1) } }
            signaling::Message::Busy => Part::Busy,
        };
        self.voice.say(&Word::Tell { who: who.into(), id: id.as_u64(), device, part });
        Ok(())
    }
    fn send_call_message(&self, _: UserId, _: Vec<u8>, _: group_call::SignalingMessageUrgency) -> Result<()> { Ok(()) }
    fn send_call_message_to_group(&self, _: group_call::GroupId, _: Vec<u8>, _: group_call::SignalingMessageUrgency, _: HashSet<UserId>) -> Result<()> { Ok(()) }
    fn send_call_message_to_adhoc_group(&self, _: Vec<u8>, _: group_call::SignalingMessageUrgency, _: u64, _: HashMap<UserId, Vec<u8>>) -> Result<()> { Ok(()) }
}

impl CallStateHandler for Ear {
    fn handle_call_state(&self, _: &str, id: CallId, state: CallState) -> Result<()> { let _ = self.to.send(crate::Event::Signal(Event::State(id, state))); Ok(()) }
    fn handle_remote_audio_state(&self, _: &str, on: bool) -> Result<()> { self.voice.say(&Word::Mute(!on)); Ok(()) }
    fn handle_remote_video_state(&self, _: &str, on: bool) -> Result<()> { self.voice.say(&Word::Camera(on)); Ok(()) }
    fn handle_remote_sharing_screen(&self, _: &str, _: bool) -> Result<()> { Ok(()) }
    fn handle_network_route(&self, _: &str, _: NetworkRoute) -> Result<()> { Ok(()) }
    fn handle_audio_levels(&self, _: &str, _: AudioLevel, _: AudioLevel) -> Result<()> { Ok(()) }
    fn handle_low_bandwidth_for_video(&self, _: &str, _: bool) -> Result<()> { Ok(()) }
}
impl GroupUpdateHandler for Ear { fn handle_group_update(&self, _: GroupUpdate) -> Result<()> { Ok(()) } }
impl http::Delegate for Ear { fn send_request(&self, _: u32, _: http::Request) {} }

struct Sink(Arc<Show>);
impl VideoSink for Sink {
    fn on_video_frame(&self, _: DemuxId, frame: VideoFrame) { self.0.draw(frame); }
    fn box_clone(&self) -> Box<dyn VideoSink> { Box::new(Sink(self.0.clone())) }
}
