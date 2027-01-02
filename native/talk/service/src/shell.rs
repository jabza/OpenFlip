// The line to the screens: one packet is one message, its parts are divided by
// line breaks, and only the last part can have line breaks itself. Pictures go
// as shared memory beside a packet.
use std::io;
use std::os::fd::{AsRawFd, FromRawFd, OwnedFd, RawFd};
use std::path::Path;
use tokio::io::unix::AsyncFd;

const PACKET: usize = 128 * 1024;

pub struct Shell { listener: AsyncFd<OwnedFd>, peer: Option<AsyncFd<OwnedFd>> }

#[derive(Debug)]
pub enum Heard { Came, Went, Said(String, Option<OwnedFd>) }

fn check(n: isize) -> io::Result<usize> { if n < 0 { Err(io::Error::last_os_error()) } else { Ok(n as usize) } }
// Nothing else has these, so nothing closes them while they are watched.
pub fn watch(fd: OwnedFd) -> io::Result<AsyncFd<OwnedFd>> { unsafe { AsyncFd::register(fd) }.map_err(Into::into) }
fn owned(fd: libc::c_int) -> io::Result<OwnedFd> { check(fd as isize)?; Ok(unsafe { OwnedFd::from_raw_fd(fd) }) }

/// Two ends of a line. Only the first is for this process.
pub fn pair() -> io::Result<(OwnedFd, OwnedFd)> {
    let mut two = [0; 2];
    check(unsafe { libc::socketpair(libc::AF_UNIX, libc::SOCK_SEQPACKET | libc::SOCK_CLOEXEC, 0, two.as_mut_ptr()) } as isize)?;
    let two = two.map(|fd| unsafe { OwnedFd::from_raw_fd(fd) });
    check(unsafe { libc::fcntl(two[0].as_raw_fd(), libc::F_SETFL, libc::O_NONBLOCK) } as isize)?;
    let [ours, theirs] = two;
    Ok((ours, theirs))
}

impl Shell {
    /// systemd opens it first, so that the service only starts once somebody wants it.
    pub fn open(path: Option<&Path>) -> io::Result<Shell> {
        let fd = match path {
            None => {
                let fd = unsafe { OwnedFd::from_raw_fd(3) };
                check(unsafe { libc::fcntl(3, libc::F_SETFL, libc::O_NONBLOCK) } as isize)?;
                check(unsafe { libc::fcntl(3, libc::F_SETFD, libc::FD_CLOEXEC) } as isize)?;
                fd
            }
            Some(path) => {
                let _ = std::fs::remove_file(path);
                let fd = owned(unsafe { libc::socket(libc::AF_UNIX, libc::SOCK_SEQPACKET | libc::SOCK_NONBLOCK | libc::SOCK_CLOEXEC, 0) })?;
                let mut a: libc::sockaddr_un = unsafe { std::mem::zeroed() };
                a.sun_family = libc::AF_UNIX as libc::sa_family_t;
                let name = path.as_os_str().as_encoded_bytes();
                if name.len() >= a.sun_path.len() { return Err(io::ErrorKind::InvalidInput.into()); }
                for (to, from) in a.sun_path.iter_mut().zip(name) { *to = *from as libc::c_char; }
                check(unsafe { libc::bind(fd.as_raw_fd(), (&raw const a).cast(), size_of_val(&a) as u32) } as isize)?;
                check(unsafe { libc::listen(fd.as_raw_fd(), 2) } as isize)?;
                fd
            }
        };
        Ok(Shell { listener: watch(fd)?, peer: None })
    }

    pub fn here(&self) -> bool { self.peer.is_some() }

    /// Safe to drop while it waits.
    pub async fn next(&mut self) -> Heard {
        loop {
            let accept = async {
                loop {
                    let Ok(mut ready) = self.listener.readable().await else { return std::future::pending().await };
                    let fd = unsafe { libc::accept4(self.listener.as_raw_fd(), std::ptr::null_mut(), std::ptr::null_mut(), libc::SOCK_NONBLOCK | libc::SOCK_CLOEXEC) };
                    match owned(fd) { Ok(fd) => return fd, Err(_) => ready.clear_ready() }
                }
            };
            let Some(peer) = &self.peer else {
                let fd = accept.await;
                self.peer = watch(fd).ok();
                if self.here() { return Heard::Came; }
                continue;
            };
            tokio::select! {
                // A new shell after one that crashed
                fd = accept => { self.peer = watch(fd).ok(); return Heard::Came; }
                said = receive(peer) => match said {
                    Some((text, file)) => return Heard::Said(text, file),
                    None => { self.peer = None; return Heard::Went; }
                }
            }
        }
    }

    pub fn say(&mut self, words: &str) { self.give(words, None) }

    pub fn give(&mut self, words: &str, file: Option<RawFd>) {
        let Some(peer) = &self.peer else { return };
        // A shell that doesn't read for so long is stuck. It gets everything again when it comes back.
        if let Err(e) = send(peer.as_raw_fd(), words, file) { log::warn!("The screens don't listen: {e}"); }
    }
}

pub fn send(to: RawFd, words: &str, file: Option<RawFd>) -> io::Result<usize> {
    let mut iov = libc::iovec { iov_base: words.as_ptr() as *mut _, iov_len: words.len() };
    let mut m: libc::msghdr = unsafe { std::mem::zeroed() };
    (m.msg_iov, m.msg_iovlen) = (&mut iov, 1);
    let mut room = [0u64; 4];
    if let Some(fd) = file {
        m.msg_control = room.as_mut_ptr().cast();
        m.msg_controllen = unsafe { libc::CMSG_SPACE(size_of::<RawFd>() as u32) } as _;
        unsafe {
            let c = libc::CMSG_FIRSTHDR(&m);
            (*c).cmsg_level = libc::SOL_SOCKET;
            (*c).cmsg_type = libc::SCM_RIGHTS;
            (*c).cmsg_len = libc::CMSG_LEN(size_of::<RawFd>() as u32) as _;
            libc::CMSG_DATA(c).cast::<RawFd>().write_unaligned(fd);
        }
    }
    check(unsafe { libc::sendmsg(to, &m, libc::MSG_NOSIGNAL) })
}

/// One packet and the file that came with it. None at the end.
fn take(from: RawFd, n: usize) -> io::Result<(String, Option<OwnedFd>)> {
    let mut buffer = vec![0u8; n.min(PACKET)];
    let mut iov = libc::iovec { iov_base: buffer.as_mut_ptr().cast(), iov_len: buffer.len() };
    let (mut m, mut room): (libc::msghdr, [u64; 4]) = (unsafe { std::mem::zeroed() }, [0; 4]);
    (m.msg_iov, m.msg_iovlen, m.msg_control, m.msg_controllen) = (&mut iov, 1, room.as_mut_ptr().cast(), size_of_val(&room) as _);
    let n = check(unsafe { libc::recvmsg(from, &mut m, libc::MSG_CMSG_CLOEXEC) })?;
    let mut file = None;
    unsafe {
        let c = libc::CMSG_FIRSTHDR(&m);
        if !c.is_null() && (*c).cmsg_level == libc::SOL_SOCKET && (*c).cmsg_type == libc::SCM_RIGHTS {
            let many = ((*c).cmsg_len as usize - libc::CMSG_LEN(0) as usize) / size_of::<RawFd>();
            // Each one is closed again, except the last.
            for i in 0..many { file = Some(OwnedFd::from_raw_fd(libc::CMSG_DATA(c).cast::<RawFd>().add(i).read_unaligned())); }
        }
    }
    buffer.truncate(n);
    Ok((String::from_utf8_lossy(&buffer).into_owned(), file))
}

pub async fn receive(peer: &AsyncFd<OwnedFd>) -> Option<(String, Option<OwnedFd>)> {
    loop {
        let mut ready = peer.readable().await.ok()?;
        let mut size = 0usize;
        // How long the packet is, before there is room for it
        let peek = unsafe { libc::recv(peer.as_raw_fd(), (&raw mut size).cast(), 0, libc::MSG_PEEK | libc::MSG_TRUNC) };
        match check(peek) {
            Ok(0) => return None,
            Ok(n) => {
                return take(peer.as_raw_fd(), n).ok();
            }
            Err(e) if e.kind() == io::ErrorKind::WouldBlock => ready.clear_ready(),
            Err(e) if e.kind() == io::ErrorKind::Interrupted => {}
            Err(_) => return None,
        }
    }
}

#[cfg(test)]
pub mod tests {
    use super::*;

    /// The other end, as the shell in C does it.
    pub struct Screen(pub OwnedFd);
    impl Screen {
        pub fn open(path: &Path) -> Screen {
            let fd = owned(unsafe { libc::socket(libc::AF_UNIX, libc::SOCK_SEQPACKET | libc::SOCK_CLOEXEC, 0) }).unwrap();
            let mut a: libc::sockaddr_un = unsafe { std::mem::zeroed() };
            a.sun_family = libc::AF_UNIX as libc::sa_family_t;
            for (to, from) in a.sun_path.iter_mut().zip(path.as_os_str().as_encoded_bytes()) { *to = *from as libc::c_char; }
            check(unsafe { libc::connect(fd.as_raw_fd(), (&raw const a).cast(), size_of_val(&a) as u32) } as isize).unwrap();
            Screen(fd)
        }
        pub fn say(&self, words: &str) { send(self.0.as_raw_fd(), words, None).unwrap(); }
        pub fn give(&self, words: &str, file: RawFd) { send(self.0.as_raw_fd(), words, Some(file)).unwrap(); }
        pub fn hear(&self, ms: i32) -> Option<(String, Option<OwnedFd>)> {
            let mut p = libc::pollfd { fd: self.0.as_raw_fd(), events: libc::POLLIN, revents: 0 };
            if unsafe { libc::poll(&mut p, 1, ms) } <= 0 { return None; }
            take(self.0.as_raw_fd(), PACKET).ok()
        }
    }

    #[tokio::test]
    async fn packets_come_whole_and_a_new_shell_takes_over() {
        let path = std::env::temp_dir().join(format!("openflip-fc-shell-{}", std::process::id()));
        let mut shell = Shell::open(Some(&path)).unwrap();
        let screen = Screen::open(&path);
        assert!(matches!(shell.next().await, Heard::Came));
        let long = "é\n".repeat(20000);
        screen.say("first");
        screen.say(&long);
        assert!(matches!(shell.next().await, Heard::Said(t, None) if t == "first"));
        assert!(matches!(shell.next().await, Heard::Said(t, None) if t == long));
        shell.say("status\n1");
        assert_eq!(screen.hear(1000).unwrap().0, "status\n1");
        let second = Screen::open(&path);
        assert!(matches!(shell.next().await, Heard::Came));
        shell.say("two");
        assert_eq!((second.hear(1000).unwrap().0.as_str(), screen.hear(0).unwrap_or_default().0.as_str()), ("two", ""));
        drop(second);
        assert!(matches!(shell.next().await, Heard::Went));
        std::fs::remove_file(&path).unwrap();
    }
}
