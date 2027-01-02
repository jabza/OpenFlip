// The phone's own camera, or for tests something that moves
use std::ffi::{c_int, c_void};
use std::time::{Duration, Instant};

pub const VIEW: (usize, usize) = (240, 320);
pub const LARGE: (usize, usize) = (800, 600);

unsafe extern "C" {
    fn talk_camera_open(large: c_int) -> *mut c_void;
    fn talk_camera_next(camera: *mut c_void) -> *const c_void;
    fn talk_camera_close(camera: *mut c_void);
}

pub enum Camera { Phone(*mut c_void), Pretend { next: Instant, turn: usize, view: Vec<u16>, large: Vec<u8> } }
unsafe impl Send for Camera {}

impl Camera {
    pub fn open(large: bool) -> Option<Camera> {
        if cfg!(test) || std::env::var_os("OPENFLIP_TALK_CAMERA").is_some() { return Some(Camera::Pretend { next: Instant::now(), turn: 0, view: vec![0; VIEW.0 * VIEW.1], large: vec![0; LARGE.0 * LARGE.1 * 3] }); }
        let c = unsafe { talk_camera_open(large.into()) };
        (!c.is_null()).then_some(Camera::Phone(c))
    }
    /// The next one, upright, in RGB565. Only for one that wasn't opened for large pictures
    pub fn view(&mut self) -> Option<&[u16]> {
        match self {
            Camera::Phone(c) => { let p = unsafe { talk_camera_next(*c) }; (!p.is_null()).then(|| unsafe { std::slice::from_raw_parts(p.cast(), VIEW.0 * VIEW.1) }) }
            Camera::Pretend { next, turn, view, .. } => {
                *next += Duration::from_millis(66);
                std::thread::sleep(next.saturating_duration_since(Instant::now()));
                *turn += 1;
                // A red half above a blue one, and a white bar that wanders
                for (y, row) in view.chunks_exact_mut(VIEW.0).enumerate() { row.fill(if y / 20 == *turn % 16 { 0xffff } else if y < VIEW.1 / 2 { 0xf800 } else { 0x001f }); }
                Some(view)
            }
        }
    }
    /// A large one, lying on its side as the sensor does, in RGB24
    pub fn large(&mut self) -> Option<&[u8]> {
        match self {
            Camera::Phone(c) => { let p = unsafe { talk_camera_next(*c) }; (!p.is_null()).then(|| unsafe { std::slice::from_raw_parts(p.cast(), LARGE.0 * LARGE.1 * 3) }) }
            Camera::Pretend { large, .. } => { for (i, p) in large.chunks_exact_mut(3).enumerate() { p.copy_from_slice(if i % LARGE.0 < LARGE.0 / 2 { &[255, 0, 0] } else { &[0, 0, 255] }); } Some(large) }
        }
    }
}
impl Drop for Camera { fn drop(&mut self) { if let Camera::Phone(c) = self { unsafe { talk_camera_close(*c) } } } }
