//! The microphone, and the earpiece or the loudspeaker. Which one of those plays is the
//! shell's wish, and openflip-device leads the sound there.
use ringrtc::webrtc::audio_device_module::{Input, Output, SOUND, Sound};
use std::ffi::{c_char, c_int, c_long, c_uint, c_ulong, c_void};
use std::io::{Read, Write};
use std::path::PathBuf;
use std::ptr::null_mut;
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering::Relaxed};
use std::time::{Duration, Instant};

#[link(name = "asound")]
unsafe extern "C" {
    fn snd_pcm_open(pcm: *mut *mut c_void, name: *const c_char, stream: c_int, mode: c_int) -> c_int;
    fn snd_pcm_close(pcm: *mut c_void) -> c_int;
    fn snd_pcm_set_params(pcm: *mut c_void, format: c_int, access: c_int, channels: c_uint, rate: c_uint, resample: c_int, latency: c_uint) -> c_int;
    fn snd_pcm_writei(pcm: *mut c_void, data: *const c_void, frames: c_ulong) -> c_long;
    fn snd_pcm_readi(pcm: *mut c_void, data: *mut c_void, frames: c_ulong) -> c_long;
    fn snd_pcm_recover(pcm: *mut c_void, error: c_int, silent: c_int) -> c_int;
    fn snd_pcm_delay(pcm: *mut c_void, frames: *mut c_long) -> c_int;
    fn snd_pcm_drop(pcm: *mut c_void) -> c_int;
}

/// Enough for a voice, and it spares the processor
const RATE: u32 = 16000;
/// This much is always on its way out. The phone's mixer works in steps of 20 ms.
const AHEAD: c_long = RATE as c_long * 50 / 1000;
const LATENCY: u32 = 160_000;

const PLAY: c_int = 0;
const RECORD: c_int = 1;

struct Card { pcm: *mut c_void, broke: u32 }
impl Card {
    fn open(stream: c_int) -> Option<Card> {
        let mut pcm = null_mut();
        // See /etc/asound.conf. A PC has only the second.
        let names: &[&std::ffi::CStr] = if stream == PLAY { &[c"call", c"default"] } else { &[c"default"] };
        if !names.iter().any(|n| unsafe { snd_pcm_open(&mut pcm, n.as_ptr(), stream, 0) } >= 0) { return None; }
        let card = Card { pcm, broke: 0 };
        const S16: c_int = 2; const INTERLEAVED: c_int = 3;
        (unsafe { snd_pcm_set_params(pcm, S16, INTERLEAVED, 1, RATE, 1, LATENCY) } >= 0).then_some(card)
    }
    fn delay(&self) -> c_long { let mut n = 0; if unsafe { snd_pcm_delay(self.pcm, &mut n) } < 0 { 0 } else { n.max(0) } }
    fn mend(&mut self, error: c_long) -> bool { self.broke += 1; self.broke < 50 && unsafe { snd_pcm_recover(self.pcm, error as c_int, 1) } >= 0 }
}
impl Drop for Card { fn drop(&mut self) { unsafe { snd_pcm_drop(self.pcm); snd_pcm_close(self.pcm); } } }

fn ms(frames: c_long) -> u32 { (frames * 1000 / RATE as c_long) as u32 }

impl Input for Card {
    fn read(&mut self, samples: &mut [i16]) -> Option<u32> {
        let mut have = 0;
        while have < samples.len() {
            let n = unsafe { snd_pcm_readi(self.pcm, samples[have..].as_mut_ptr().cast(), (samples.len() - have) as c_ulong) };
            if n > 0 { have += n as usize; self.broke = 0; } else if !self.mend(n) { return None; }
        }
        Some(ms(self.delay()) + 10)
    }
}
impl Output for Card {
    fn wait(&mut self) -> Option<u32> {
        // A card that stands still would keep this here for ever.
        for _ in 0..200 {
            let on_its_way = self.delay();
            if on_its_way <= AHEAD { return Some(ms(on_its_way)); }
            std::thread::sleep(Duration::from_millis(ms(on_its_way - AHEAD).clamp(1, 20) as u64));
        }
        None
    }
    fn write(&mut self, samples: &[i16]) -> bool {
        let mut at = 0;
        while at < samples.len() {
            let n = unsafe { snd_pcm_writei(self.pcm, samples[at..].as_ptr().cast(), (samples.len() - at) as c_ulong) };
            if n > 0 { at += n as usize; self.broke = 0; } else if !self.mend(n) { return false; }
        }
        true
    }
}

struct Phone;
impl Sound for Phone {
    fn rate(&self) -> u32 { RATE }
    fn input(&self) -> Option<Box<dyn Input>> { Card::open(RECORD).map(|c| Box::new(c) as _) }
    fn output(&self) -> Option<Box<dyn Output>> { Card::open(PLAY).map(|c| Box::new(c) as _) }
}

/// What a caller hears while it rings on the other side. The phone network plays that
/// by itself, and here nobody else does.
pub struct Ringing(Arc<AtomicBool>);
impl Ringing {
    pub fn start() -> Ringing {
        let over = Arc::new(AtomicBool::new(std::env::var_os(FILES).is_some()));
        let ended = over.clone();
        std::thread::spawn(move || {
            let mut card = if ended.load(Relaxed) { None } else { Card::open(PLAY) };
            let (mut at, part) = (0, RATE as usize / 50);
            while !ended.load(Relaxed) && let Some(c) = &mut card {
                let samples: Vec<i16> = (at..at + part).map(ringing).collect();
                if !c.write(&samples) { break; }
                at += part;
            }
        });
        Ringing(over)
    }
}
impl Drop for Ringing { fn drop(&mut self) { self.0.store(true, Relaxed); } }
/// 425 Hz for a second, then four without, as in most countries. It begins and ends softly.
fn ringing(at: usize) -> i16 {
    let (at, edge, second) = (at % (RATE as usize * 5), RATE as usize / 100, RATE as usize);
    if at >= second { return 0; }
    let loud = at.min(second - at).min(edge) as f32 / edge as f32;
    ((at as f32 * 425.0 * std::f32::consts::TAU / RATE as f32).sin() * 3000.0 * loud) as i16
}

/// For tests: files in place of a card, at the speed of sound
struct Files(PathBuf);
const FILES: &str = "OPENFLIP_CALLS_SOUND";
struct Tape { file: std::fs::File, next: Instant }
impl Tape { fn wait(&mut self) { self.next += Duration::from_millis(10); std::thread::sleep(self.next.saturating_duration_since(Instant::now())); } }
impl Input for Tape {
    fn read(&mut self, samples: &mut [i16]) -> Option<u32> {
        self.wait();
        let mut bytes = vec![0; samples.len() * 2];
        let n = self.file.read(&mut bytes).ok()?;
        bytes[n..].fill(0);
        for (s, b) in samples.iter_mut().zip(bytes.chunks_exact(2)) { *s = i16::from_le_bytes([b[0], b[1]]); }
        Some(10)
    }
}
impl Output for Tape {
    fn wait(&mut self) -> Option<u32> { Tape::wait(self); Some(50) }
    fn write(&mut self, samples: &[i16]) -> bool { self.file.write_all(&samples.iter().flat_map(|s| s.to_le_bytes()).collect::<Vec<_>>()).is_ok() }
}
impl Sound for Files {
    fn rate(&self) -> u32 { RATE }
    fn input(&self) -> Option<Box<dyn Input>> { Some(Box::new(Tape { file: std::fs::File::open(self.0.join("in.raw")).ok()?, next: Instant::now() })) }
    fn output(&self) -> Option<Box<dyn Output>> { Some(Box::new(Tape { file: std::fs::File::create(self.0.join("out.raw")).ok()?, next: Instant::now() })) }
}

pub fn choose() {
    let _ = SOUND.set(match std::env::var_os(FILES) { Some(dir) => Box::new(Files(dir.into())), None => Box::new(Phone) });
}
