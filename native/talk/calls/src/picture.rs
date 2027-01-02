//! Pictures of a call, from the other side and from the phone's own camera, for the shell
use crate::Voice;
use crate::carry::Word;
use crate::camera::{Camera, VIEW};
use crate::screen::Screen;
use ringrtc::webrtc::media::{VideoFrame, VideoPixelFormat};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};

/// The largest that the shell shows: the whole screen, and a corner of it
pub const THEIRS: (u32, u32) = (240, 320);
pub const OWN: (u32, u32) = (80, 60);

pub struct Show { voice: Voice, own: bool, screen: Mutex<Option<Screen>> }
impl Show {
    pub fn new(voice: Voice, own: bool) -> Show { Show { voice, own, screen: Mutex::new(None) } }

    /// Draws a picture and says so. It is fitted in, and never stretched.
    pub fn draw(&self, frame: VideoFrame) {
        let frame = frame.apply_rotation();
        let (w, h) = fit((frame.width(), frame.height()), if self.own { OWN } else { THEIRS });
        if w == 0 { return; }
        let small = if (w, h) == (frame.width(), frame.height()) { frame } else { frame.scale(w, h) };
        let Ok(mut screen) = self.screen.lock() else { return };
        if screen.is_none() {
            let Ok(s) = Screen::new() else { return };
            self.voice.say_with(&Word::Screen { own: self.own }, Some(s.fd()));
            *screen = Some(s);
        }
        let (Some(s), Some(yuv)) = (&*screen, small.as_i420()) else { return };
        let slot = s.next();
        let (w, h) = (w as usize, h as usize);
        paint(yuv, w, h, s.slot(slot));
        self.voice.say(&Word::Shown { own: self.own, w, h, slot });
    }
}

/// Even on both sides, since two rows share their colours
fn fit((w, h): (u32, u32), (most_w, most_h): (u32, u32)) -> (u32, u32) {
    if w < 2 || h < 2 || w > 8192 || h > 8192 { return (0, 0); }
    let (a, b) = if w * most_h > h * most_w { (most_w, h * most_w / w) } else { (w * most_h / h, most_h) };
    ((a & !1).max(2), (b & !1).max(2))
}

/// BT.601, of the narrow range that cameras use
fn paint(yuv: &[u8], w: usize, h: usize, out: &mut [u16]) {
    let (y, rest) = yuv.split_at(w * h);
    let (u, v) = rest.split_at(w / 2 * (h / 2));
    for row in 0..h {
        let (us, vs) = (&u[row / 2 * (w / 2)..][..w / 2], &v[row / 2 * (w / 2)..][..w / 2]);
        for (x, (out, &y)) in out[row * w..][..w].iter_mut().zip(&y[row * w..][..w]).enumerate() {
            let (c, d, e) = (298 * (y as i32 - 16) + 128, us[x / 2] as i32 - 128, vs[x / 2] as i32 - 128);
            let (r, g, b) = ((c + 409 * e) >> 8, (c - 100 * d - 208 * e) >> 8, (c + 516 * d) >> 8);
            *out = ((r.clamp(0, 255) as u16 >> 3) << 11) | ((g.clamp(0, 255) as u16 >> 2) << 5) | (b.clamp(0, 255) as u16 >> 3);
        }
    }
}

/// The other way round
fn take(view: &[u16], w: usize, h: usize, yuv: &mut [u8]) {
    let (ys, rest) = yuv.split_at_mut(w * h);
    let (us, vs) = rest.split_at_mut(w / 2 * (h / 2));
    let parts = |c: u16| { let (r, g, b) = ((c >> 11) as i32, (c >> 5 & 63) as i32, (c & 31) as i32); (r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2) };
    for (y, &c) in ys.iter_mut().zip(view) { let (r, g, b) = parts(c); *y = (((66 * r + 129 * g + 25 * b + 128) >> 8) + 16) as u8; }
    for row in 0..h / 2 {
        for x in 0..w / 2 {
            let at = row * 2 * w + x * 2;
            let (mut r, mut g, mut b) = (0, 0, 0);
            for c in [view[at], view[at + 1], view[at + w], view[at + w + 1]] { let p = parts(c); r += p.0; g += p.1; b += p.2; }
            us[row * (w / 2) + x] = (((-38 * r - 74 * g + 112 * b + 512) >> 10) + 128) as u8;
            vs[row * (w / 2) + x] = (((112 * r - 94 * g - 18 * b + 512) >> 10) + 128) as u8;
        }
    }
}

pub fn frame(yuv: &[u8], w: usize, h: usize) -> VideoFrame { VideoFrame::copy_from_slice(w as u32, h as u32, VideoPixelFormat::I420, yuv) }

/// The phone's camera for as long as this lives
pub struct Eye { stop: Arc<AtomicBool>, thread: Option<std::thread::JoinHandle<()>> }
impl Eye {
    pub fn open(voice: Voice, own: Arc<Show>, mut to: impl FnMut(&[u8], usize, usize) + Send + 'static) -> Eye {
        let stop = Arc::new(AtomicBool::new(false));
        let told = stop.clone();
        let thread = std::thread::Builder::new().name("camera".into()).spawn(move || {
            let mut camera = Camera::open(false);
            voice.say(&Word::OwnCamera(camera.is_some()));
            let mut yuv = vec![0; VIEW.0 * VIEW.1 * 3 / 2];
            while let Some(c) = &mut camera && !told.load(Ordering::Relaxed) {
                let Some(view) = c.view() else { voice.say(&Word::OwnCamera(false)); return };
                take(view, VIEW.0, VIEW.1, &mut yuv);
                to(&yuv, VIEW.0, VIEW.1);
                own.draw(frame(&yuv, VIEW.0, VIEW.1));
            }
        }).ok();
        Eye { stop, thread }
    }
}
impl Drop for Eye { fn drop(&mut self) { self.stop.store(true, Ordering::Relaxed); if let Some(t) = self.thread.take() { let _ = t.join(); } } }

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn fits_without_stretching() {
        assert_eq!(fit((480, 640), THEIRS), (240, 320));
        assert_eq!(fit((1280, 720), THEIRS), (240, 134));
        assert_eq!(fit((320, 240), OWN), (80, 60));
        assert_eq!(fit((1, 1), OWN), (0, 0));
    }

    #[test]
    fn colours() {
        let mut out = [0; 4];
        for (yuv, want) in [([235; 4], 0xffff), ([16; 4], 0)] {
            paint(&[&yuv[..], &[128, 128]].concat(), 2, 2, &mut out);
            assert_eq!(out, [want; 4]);
        }
        paint(&[81, 81, 81, 81, 90, 240], 2, 2, &mut out);
        assert!(out[0] >> 11 >= 30 && out[0] & 31 < 2, "red: {:04x}", out[0]);
        for colour in [0xf800u16, 0x07e0, 0x001f, 0xffff, 0, 0x8410] {
            let (mut yuv, mut back) = ([0; 6], [0; 4]);
            take(&[colour; 4], 2, 2, &mut yuv);
            paint(&yuv, 2, 2, &mut back);
            let near = |shift: u16, mask: u16| (colour >> shift & mask).abs_diff(back[0] >> shift & mask) <= 2;
            assert!(near(11, 31) && near(5, 63) && near(0, 31), "{colour:04x} {:04x}", back[0]);
        }
    }
}
