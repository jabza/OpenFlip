//! Carries one call: sound, pictures and the way between two phones. The service for
//! Messages starts it with a socket to talk over, and it ends when that closes.
#[path = "../../service/src/camera.rs"]
#[allow(dead_code)]
mod camera;
mod picture;
#[path = "../../service/src/carry.rs"]
mod carry;
#[path = "../../service/src/screen.rs"]
mod screen;
mod signal;
mod sound;
mod telegram;

use carry::{Order, Over, Word};
use std::os::fd::{FromRawFd, OwnedFd, RawFd, AsRawFd};
use std::sync::Arc;
use std::sync::mpsc;

/// To the service. Any thread may speak.
#[derive(Clone)]
pub struct Voice(Arc<OwnedFd>);
impl Voice {
    pub fn say(&self, word: &Word) { self.say_with(word, None); }
    pub fn say_with(&self, word: &Word, fd: Option<RawFd>) {
        let words = serde_json::to_vec(word).expect("plain words");
        let mut part = libc::iovec { iov_base: words.as_ptr().cast_mut().cast(), iov_len: words.len() };
        let mut room = [0u64; 4];
        unsafe {
            let mut m: libc::msghdr = std::mem::zeroed();
            (m.msg_iov, m.msg_iovlen) = (&mut part, 1);
            if let Some(fd) = fd {
                (m.msg_control, m.msg_controllen) = (room.as_mut_ptr().cast(), libc::CMSG_SPACE(4) as _);
                let c = libc::CMSG_FIRSTHDR(&m);
                ((*c).cmsg_level, (*c).cmsg_type, (*c).cmsg_len) = (libc::SOL_SOCKET, libc::SCM_RIGHTS, libc::CMSG_LEN(4) as _);
                libc::CMSG_DATA(c).cast::<RawFd>().write_unaligned(fd);
            }
            libc::sendmsg(self.0.as_raw_fd(), &m, libc::MSG_NOSIGNAL);
        }
    }
}

/// Everything that happens comes one after the other.
pub enum Event { Order(Order), Signal(signal::Event), Gone }

fn listen(fd: RawFd, to: mpsc::Sender<Event>) {
    let mut room = vec![0u8; 256 << 10];
    loop {
        let n = unsafe { libc::recv(fd, room.as_mut_ptr().cast(), room.len(), 0) };
        if n < 0 && std::io::Error::last_os_error().kind() == std::io::ErrorKind::Interrupted { continue; }
        if n <= 0 { let _ = to.send(Event::Gone); return; }
        match serde_json::from_slice(&room[..n as usize]) {
            Ok(order) => if to.send(Event::Order(order)).is_err() { return },
            Err(e) => log::error!("an order that isn't one: {e}"),
        }
    }
}

struct Log;
impl log::Log for Log {
    fn enabled(&self, m: &log::Metadata) -> bool { m.level() <= log::max_level() }
    fn log(&self, r: &log::Record) { if self.enabled(r.metadata()) { eprintln!("<{}>calls: {}", match r.level() { log::Level::Error => 3, log::Level::Warn => 4, _ => 6 }, r.args()); } }
    fn flush(&self) {}
}

fn main() -> std::process::ExitCode {
    // Their journals would tell who talks to whom, so only what goes wrong is kept.
    let _ = log::set_logger(&Log).map(|_| log::set_max_level(if std::env::var_os("OPENFLIP_CALLS_LOUD").is_some() { log::LevelFilter::Info } else { log::LevelFilter::Error }));
    let socket = unsafe { libc::dup(0) };
    if socket < 0 { return 1.into(); }
    let voice = Voice(Arc::new(unsafe { OwnedFd::from_raw_fd(socket) }));
    let (to, events) = mpsc::channel();
    let (heard, fd) = (to.clone(), voice.0.as_raw_fd());
    std::thread::spawn(move || listen(fd, heard));
    sound::choose();
    let mut desk = Desk { voice, to, signal: None, telegram: None, muted: false, camera: false, rings: None };
    for event in events {
        let went = match event {
            Event::Order(o) => desk.order(o),
            Event::Signal(e) => desk.signal.as_mut().map_or(Ok(()), |s| s.event(e)),
            Event::Gone => break,
        };
        if let Err(e) = went { log::error!("{e}"); desk.voice.say(&Word::Over(Over::Failed)); }
    }
    // The engines have threads in C++ that take their time to end. Nobody waits for them.
    if let Some(s) = &mut desk.signal { s.end(); }
    std::process::exit(0)
}

/// Each call has one of the two engines.
struct Desk { voice: Voice, to: mpsc::Sender<Event>, signal: Option<signal::Signal>, telegram: Option<telegram::Telegram>, muted: bool, camera: bool, rings: Option<sound::Ringing> }
impl Desk {
    fn order(&mut self, order: Order) -> anyhow::Result<()> {
        match order {
            Order::Rings(on) => self.rings = on.then(sound::Ringing::start),
            Order::Begin { agreed, little } => {
                let mut t = telegram::Telegram::new(self.voice.clone(), agreed, little)?;
                // The owner may have chosen these while it rang.
                if self.muted { t.order(Order::Mute(true)); }
                if self.camera { t.order(Order::Camera(true)); }
                self.telegram = Some(t);
            }
            Order::Ways { .. } | Order::Dial { .. } | Order::Hear { .. } if self.signal.is_none() => {
                let mut s = signal::Signal::new(self.voice.clone(), self.to.clone())?;
                if self.muted { s.order(Order::Mute(true))?; }
                s.order(order)?;
                self.signal = Some(s);
            }
            order => {
                if let Order::Mute(on) = order { self.muted = on; }
                if let Order::Camera(on) = order { self.camera = on; }
                if let Some(t) = &mut self.telegram { t.order(order); } else if let Some(s) = &mut self.signal { s.order(order)?; }
            }
        }
        Ok(())
    }
}
