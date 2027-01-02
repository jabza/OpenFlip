//! Calls of Telegram, by tgcalls, its own engine. telegram/engine.cc has the other half.
use crate::Voice;
use crate::carry::{Agreed, Bytes, Order, Over, Word};
use crate::picture::{Eye, Show, frame};
use anyhow::Result;
use ringrtc::webrtc::audio_device_module::AudioDeviceModule;
use std::ffi::{CString, c_char, c_int, c_void};
use std::sync::{Arc, Mutex};

#[repr(C)]
struct Server { id: u8, turn: bool, tcp: bool, port: u16, host: *const c_char, user: *const c_char, password: *const c_char }
#[repr(C)]
struct Call {
    this: *const Ear,
    state: extern "C" fn(&Ear, c_int),
    media: extern "C" fn(&Ear, bool, bool),
    signal: extern "C" fn(&Ear, *const u8, usize),
    frame: extern "C" fn(&Ear, *const u8, c_int, c_int),
    sound: *const c_void, sound_calls: *const c_void,
    key: *const u8,
    outgoing: bool, p2p: bool, little: bool,
    connect_timeout: f64, packet_timeout: f64,
    version: *const c_char, custom: *const c_char,
    servers: *const Server, server_count: usize,
}
unsafe extern "C" {
    fn openflip_telegram_start(call: *const Call) -> *mut c_void;
    fn openflip_telegram_hear(engine: *mut c_void, data: *const u8, size: usize);
    fn openflip_telegram_mute(engine: *mut c_void, on: bool);
    fn openflip_telegram_camera(engine: *mut c_void, on: bool);
    fn openflip_telegram_push(i420: *const u8, w: c_int, h: c_int);
}

/// What the engine calls back, on threads of its own
struct Ear { voice: Voice, theirs: Show, was: Mutex<(bool, bool)> }
fn bytes<'a>(at: *const u8, size: usize) -> &'a [u8] { if size == 0 { &[] } else { unsafe { std::slice::from_raw_parts(at, size) } } }
extern "C" fn state(ear: &Ear, state: c_int) { match state { 2 => ear.voice.say(&Word::Talks), 3 => ear.voice.say(&Word::Over(Over::Failed)), 4 => ear.voice.say(&Word::LostTouch), _ => {} } }
extern "C" fn media(ear: &Ear, muted: bool, camera: bool) {
    let Ok(mut was) = ear.was.lock() else { return };
    if was.0 != muted { ear.voice.say(&Word::Mute(muted)); }
    if was.1 != camera { ear.voice.say(&Word::Camera(camera)); }
    *was = (muted, camera);
}
extern "C" fn signal(ear: &Ear, data: *const u8, size: usize) { ear.voice.say(&Word::Signal(Bytes(bytes(data, size).to_vec()))); }
extern "C" fn picture(ear: &Ear, i420: *const u8, w: c_int, h: c_int) { let (w, h) = (w as usize, h as usize); ear.theirs.draw(frame(bytes(i420, w * h * 3 / 2), w, h)); }

pub struct Telegram { voice: Voice, engine: *mut c_void, own: Arc<Show>, eye: Option<Eye> }
impl Telegram {
    pub fn new(voice: Voice, agreed: Agreed, little: bool) -> Result<Telegram> {
        anyhow::ensure!(agreed.key.0.len() == 256, "a key of {} bytes", agreed.key.0.len());
        // The engine may still call back while the process ends, so these stay.
        let words = |s: &str| -> Result<*const c_char> { Ok(CString::new(s)?.into_raw()) };
        let servers = agreed.relays.iter().map(|r| Ok(Server { id: r.id, turn: r.turn, tcp: r.tcp, port: r.port, host: words(&r.host)?, user: words(&r.user)?, password: words(&r.password)? })).collect::<Result<Vec<_>>>()?;
        let ear: &'static Ear = Box::leak(Box::new(Ear { voice: voice.clone(), theirs: Show::new(voice.clone(), false), was: Mutex::new((false, false)) }));
        let (sound, sound_calls) = AudioDeviceModule::for_another();
        let call = Call { this: ear, state, media, signal, frame: picture, sound, sound_calls, key: agreed.key.0.as_ptr(), outgoing: agreed.outgoing, p2p: agreed.direct, little, connect_timeout: agreed.connect, packet_timeout: agreed.quiet,
            version: words(&agreed.version)?, custom: words(&agreed.more)?, servers: servers.as_ptr(), server_count: servers.len() };
        let engine = unsafe { openflip_telegram_start(&call) };
        Ok(Telegram { engine, own: Arc::new(Show::new(voice.clone(), true)), voice, eye: None })
    }

    pub fn order(&mut self, order: Order) {
        match order {
            Order::Signal(b) => unsafe { openflip_telegram_hear(self.engine, b.0.as_ptr(), b.0.len()) },
            Order::Mute(on) => unsafe { openflip_telegram_mute(self.engine, on) },
            Order::Camera(on) => {
                self.eye = None;
                unsafe { openflip_telegram_camera(self.engine, on); }
                if on { self.eye = Some(Eye::open(self.voice.clone(), self.own.clone(), |yuv, w, h| unsafe { openflip_telegram_push(yuv.as_ptr(), w as c_int, h as c_int) })); }
            }
            _ => {}
        }
    }
}
