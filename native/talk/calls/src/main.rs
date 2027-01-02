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

use carry::{Order, Word};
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
    let mut signal = match signal::Signal::new(voice.clone(), to) { Ok(s) => s, Err(e) => { log::error!("{e}"); return 1.into(); } };
    for event in events {
        let went = match event {
            Event::Order(o) => signal.order(o),
            Event::Signal(e) => signal.event(e),
            Event::Gone => break,
        };
        if let Err(e) = went { log::error!("{e}"); }
    }
    // The engine has threads in C++ that take their time to end. Nobody waits for them.
    signal.end();
    std::process::exit(0)
}
