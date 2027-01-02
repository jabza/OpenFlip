// Three pictures in memory that the shell can see and only this service can
// change. One is on the screen, one may just be read, and one is being drawn.
use std::io;
use std::os::fd::{AsRawFd, FromRawFd, OwnedFd, RawFd};
use std::sync::atomic::{AtomicUsize, Ordering};

pub const PIXELS: usize = 240 * 320;
const SLOTS: usize = 3;
pub const BYTES: usize = PIXELS * 2 * SLOTS;

pub struct Screen { fd: OwnedFd, data: *mut u16, turn: AtomicUsize }
unsafe impl Send for Screen {}
unsafe impl Sync for Screen {}

impl Screen {
    pub fn new() -> io::Result<Screen> {
        let fd = unsafe { libc::memfd_create(c"openflip-talk".as_ptr(), libc::MFD_CLOEXEC | libc::MFD_ALLOW_SEALING) };
        if fd < 0 { return Err(io::Error::last_os_error()); }
        let fd = unsafe { OwnedFd::from_raw_fd(fd) };
        if unsafe { libc::ftruncate(fd.as_raw_fd(), BYTES as libc::off_t) } < 0 { return Err(io::Error::last_os_error()); }
        let data = unsafe { libc::mmap(std::ptr::null_mut(), BYTES, libc::PROT_READ | libc::PROT_WRITE, libc::MAP_SHARED, fd.as_raw_fd(), 0) };
        if data == libc::MAP_FAILED { return Err(io::Error::last_os_error()); }
        // So that the shell, which trusts nothing from here, knows it can't shrink under its hands.
        unsafe { libc::fcntl(fd.as_raw_fd(), libc::F_ADD_SEALS, libc::F_SEAL_SHRINK | libc::F_SEAL_GROW | libc::F_SEAL_SEAL); }
        Ok(Screen { fd, data: data.cast(), turn: AtomicUsize::new(0) })
    }
    pub fn fd(&self) -> RawFd { self.fd.as_raw_fd() }
    pub fn next(&self) -> usize { self.turn.fetch_add(1, Ordering::Relaxed) % SLOTS }
    /// Only whoever just got this number from next() draws there.
    #[allow(clippy::mut_from_ref)]
    pub fn slot(&self, n: usize) -> &mut [u16] { unsafe { std::slice::from_raw_parts_mut(self.data.add(n % SLOTS * PIXELS), PIXELS) } }
}
impl Drop for Screen { fn drop(&mut self) { unsafe { libc::munmap(self.data.cast(), BYTES); } } }

/// Something that stays as it is, for the shell to look at
pub fn still(bytes: &[u8]) -> io::Result<OwnedFd> {
    let fd = unsafe { libc::memfd_create(c"openflip-talk".as_ptr(), libc::MFD_CLOEXEC | libc::MFD_ALLOW_SEALING) };
    if fd < 0 { return Err(io::Error::last_os_error()); }
    let mut file = std::fs::File::from(unsafe { OwnedFd::from_raw_fd(fd) });
    io::Write::write_all(&mut file, bytes)?;
    if unsafe { libc::fcntl(file.as_raw_fd(), libc::F_ADD_SEALS, libc::F_SEAL_SHRINK | libc::F_SEAL_GROW | libc::F_SEAL_WRITE | libc::F_SEAL_SEAL) } < 0 { return Err(io::Error::last_os_error()); }
    Ok(file.into())
}
