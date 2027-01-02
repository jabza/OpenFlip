// The sound card, and Opus, which voice messages use. Both are the system's own
// libraries: the browser brings them too, and one copy is enough.
use crate::mp4::Maker;
use std::ffi::{c_char, c_int, c_long, c_uint, c_ulong, c_void};
use std::ptr::null_mut;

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
    fn snd_pcm_prepare(pcm: *mut c_void) -> c_int;
    fn snd_pcm_start(pcm: *mut c_void) -> c_int;
    fn snd_pcm_state(pcm: *mut c_void) -> c_int;
    fn snd_lib_error_set_handler(handler: unsafe extern "C" fn()) -> c_int;
}
unsafe extern "C" { fn sound_quiet(); } // It takes what ALSA gives it. See film.c.

#[link(name = "opus")]
unsafe extern "C" {
    fn opus_decoder_create(rate: i32, channels: c_int, error: *mut c_int) -> *mut c_void;
    fn opus_decoder_destroy(d: *mut c_void);
    fn opus_decode(d: *mut c_void, data: *const u8, bytes: i32, out: *mut i16, frames: c_int, fec: c_int) -> c_int;
    fn opus_decoder_ctl(d: *mut c_void, request: c_int, ...) -> c_int;
    fn opus_encoder_create(rate: i32, channels: c_int, application: c_int, error: *mut c_int) -> *mut c_void;
    fn opus_encoder_destroy(e: *mut c_void);
    fn opus_encode(e: *mut c_void, pcm: *const i16, frames: c_int, out: *mut u8, room: i32) -> i32;
    fn opus_encoder_ctl(e: *mut c_void, request: c_int, ...) -> c_int;
}

/// Where sound goes, and the clock that films follow.
pub trait Out: Send {
    /// How many frames it took. Never waits.
    fn write(&mut self, frames: &[i16]) -> usize;
    /// Frames that were given but not heard yet
    fn waiting(&mut self) -> i64;
    /// Silence now. What wasn't heard is gone.
    fn stop(&mut self);
    /// Nothing more comes, so a short one has to start by itself.
    fn over(&mut self) {}
}

pub struct Card { pcm: *mut c_void, channels: usize }
unsafe impl Send for Card {}

const S16: c_int = 2;
const INTERLEAVED: c_int = 3;
const NONBLOCK: c_int = 1;

impl Card {
    fn open(stream: c_int, channels: usize, rate: u32, latency: u32, mode: c_int) -> Option<Card> {
        static QUIET: std::sync::Once = std::sync::Once::new();
        QUIET.call_once(|| unsafe { snd_lib_error_set_handler(sound_quiet); });
        let mut pcm = null_mut();
        // "default" is media and the microphone. See asound.conf.
        if unsafe { snd_pcm_open(&mut pcm, c"default".as_ptr(), stream, mode) } < 0 { return None; }
        let card = Card { pcm, channels };
        (unsafe { snd_pcm_set_params(pcm, S16, INTERLEAVED, channels as u32, rate, 1, latency) } >= 0).then_some(card)
    }
    pub fn play(channels: usize, rate: u32) -> Option<Card> { Card::open(0, channels, rate, 160_000, NONBLOCK) }
    pub fn listen() -> Option<Card> { Card::open(1, 1, 48000, 160_000, 0) }

    /// From the microphone. Waits until all of it is there.
    pub fn read(&mut self, out: &mut [i16]) -> bool {
        let mut have = 0;
        let mut trouble = 0;
        while have < out.len() {
            let n = unsafe { snd_pcm_readi(self.pcm, out[have..].as_mut_ptr().cast(), (out.len() - have) as c_ulong) };
            if n > 0 { have += n as usize; continue; }
            trouble += 1;
            if trouble > 5 || unsafe { snd_pcm_recover(self.pcm, n as c_int, 1) } < 0 { return false; }
        }
        true
    }
}

impl Out for Card {
    fn write(&mut self, frames: &[i16]) -> usize {
        for _ in 0..2 {
            let n = unsafe { snd_pcm_writei(self.pcm, frames.as_ptr().cast(), (frames.len() / self.channels) as c_ulong) };
            if n >= 0 { return n as usize; }
            if n as c_int == -libc::EAGAIN { return 0; }
            if unsafe { snd_pcm_recover(self.pcm, n as c_int, 1) } < 0 { return 0; }
        }
        0
    }
    fn waiting(&mut self) -> i64 {
        let mut n: c_long = 0;
        if unsafe { snd_pcm_delay(self.pcm, &mut n) } < 0 { 0 } else { n.max(0) as i64 }
    }
    fn stop(&mut self) { unsafe { snd_pcm_drop(self.pcm); snd_pcm_prepare(self.pcm); } }
    fn over(&mut self) { const PREPARED: c_int = 2; if unsafe { snd_pcm_state(self.pcm) } == PREPARED { unsafe { snd_pcm_start(self.pcm) }; } }
}
impl Drop for Card { fn drop(&mut self) { unsafe { snd_pcm_drop(self.pcm); snd_pcm_close(self.pcm); } } }

/// No sound card, or a film without sound: time goes by all the same.
pub struct Silence { rate: u32, started: Option<std::time::Instant>, given: i64, channels: usize }
impl Silence {
    pub fn new(channels: usize, rate: u32) -> Silence { Silence { rate, started: None, given: 0, channels } }
}
impl Out for Silence {
    fn write(&mut self, frames: &[i16]) -> usize {
        let room = (self.rate as i64 / 5 - self.waiting()).max(0) as usize;
        if self.waiting() == 0 { self.started = None; self.given = 0; }
        self.started.get_or_insert_with(std::time::Instant::now);
        let n = (frames.len() / self.channels).min(room);
        self.given += n as i64;
        n
    }
    fn waiting(&mut self) -> i64 { self.started.map_or(0, |s| (self.given - (s.elapsed().as_secs_f64() * self.rate as f64) as i64).max(0)) }
    fn stop(&mut self) { self.started = None; self.given = 0; }
}

pub struct Unpacker { d: *mut c_void, channels: usize }
unsafe impl Send for Unpacker {}
impl Unpacker {
    pub fn new(channels: usize) -> Option<Unpacker> {
        let mut error = 0;
        let d = unsafe { opus_decoder_create(48000, channels as c_int, &mut error) };
        (!d.is_null() && error == 0).then_some(Unpacker { d, channels })
    }
    pub fn read(&mut self, packet: &[u8], out: &mut Vec<i16>) -> bool {
        let at = out.len();
        out.resize(at + 5760 * self.channels, 0); // 120 ms is the most
        let n = unsafe { opus_decode(self.d, packet.as_ptr(), packet.len() as i32, out[at..].as_mut_ptr(), 5760, 0) };
        out.truncate(at + n.max(0) as usize * self.channels);
        n >= 0
    }
    pub fn forget(&mut self) { const RESET: c_int = 4028; unsafe { opus_decoder_ctl(self.d, RESET); } }
}
impl Drop for Unpacker { fn drop(&mut self) { unsafe { opus_decoder_destroy(self.d) } } }

pub struct Packer(*mut c_void);
unsafe impl Send for Packer {}
impl Packer {
    pub fn new() -> Option<Packer> {
        const VOICE: c_int = 2048;
        let mut error = 0;
        let e = unsafe { opus_encoder_create(48000, 1, VOICE, &mut error) };
        if e.is_null() || error != 0 { return None; }
        // As others send them: 24 kbit/s, and half of the usual effort for this processor
        unsafe { opus_encoder_ctl(e, 4002, 24000 as c_int); opus_encoder_ctl(e, 4010, 4 as c_int); }
        Some(Packer(e))
    }
    /// 20 ms
    pub fn pack(&mut self, frames: &[i16]) -> Option<Vec<u8>> {
        let mut out = vec![0; 1000];
        let n = unsafe { opus_encode(self.0, frames.as_ptr(), frames.len() as c_int, out.as_mut_ptr(), 1000) };
        out.truncate(n.max(0) as usize);
        (n > 0).then_some(out)
    }
}
impl Drop for Packer { fn drop(&mut self) { unsafe { opus_encoder_destroy(self.0) } } }

pub const FRAME: usize = 960;

/// A voice message of one speaker. Telegram wants Opus in an Ogg file, in packets of
/// 20 ms. iPhones can't play that, so for Signal it's AAC in an MP4.
pub struct Voice { into: Into, frames: u64, pub loud: Vec<u8> }
enum Into { Ogg(Ogg), Mp4(Maker) }
struct Ogg { file: ogg::PacketWriter<'static, std::io::BufWriter<std::fs::File>>, packer: Packer, held: Option<Vec<u8>> }
impl Ogg {
    fn new(path: &std::path::Path) -> Option<Ogg> {
        let mut file = ogg::PacketWriter::new(std::io::BufWriter::new(std::fs::File::create(path).ok()?));
        let mut head = b"OpusHead\x01\x01\x38\x01".to_vec(); // version, one channel, and 312 frames that the decoder drops
        head.extend(48000u32.to_le_bytes());
        head.extend([0, 0, 0]);
        file.write_packet(head, 1, ogg::PacketWriteEndInfo::EndPage, 0).ok()?;
        let mut tags = b"OpusTags".to_vec();
        tags.extend(8u32.to_le_bytes());
        tags.extend(b"OpenFlip");
        tags.extend(0u32.to_le_bytes());
        file.write_packet(tags, 1, ogg::PacketWriteEndInfo::EndPage, 0).ok()?;
        Some(Ogg { file, packer: Packer::new()?, held: None })
    }
    /// The one before goes into the file, since only then it's known if it's the last.
    fn write(&mut self, next: Option<Vec<u8>>, end: u64) -> bool {
        // A page each second, so that a player finds its way
        let how = if next.is_none() { ogg::PacketWriteEndInfo::EndStream } else if end % 48000 == 0 { ogg::PacketWriteEndInfo::EndPage } else { ogg::PacketWriteEndInfo::NormalPacket };
        std::mem::replace(&mut self.held, next).is_none_or(|p| self.file.write_packet(p, 1, how, end).is_ok())
    }
}
impl Voice {
    pub fn new(path: &std::path::Path, mp4: bool) -> Option<Voice> {
        let into = if mp4 { Into::Mp4(Maker::new(path, None, 48000)?) } else { Into::Ogg(Ogg::new(path)?) };
        Some(Voice { into, frames: 0, loud: vec![] })
    }
    pub fn add(&mut self, frames: &[i16]) -> bool {
        let fine = match &mut self.into {
            Into::Ogg(o) => o.packer.pack(frames).is_some_and(|p| o.write(Some(p), self.frames)),
            Into::Mp4(m) => m.sound(frames),
        };
        self.loud.push(level(frames));
        self.frames += FRAME as u64;
        fine
    }
    pub fn ms(&self) -> i64 { self.frames as i64 / 48 }
    /// Its length, and the picture of it that others see: 64 bars up to 100.
    pub fn end(self) -> Option<(i64, Vec<u8>)> {
        match self.into { Into::Ogg(mut o) => { o.write(None, self.frames).then_some(())?; } Into::Mp4(m) => { m.end()?; } }
        let n = self.loud.len().max(1);
        let bars = (0..64).map(|i| {
            let part = &self.loud[(i * n / 64).min(self.loud.len())..((i + 1) * n / 64).max(i * n / 64 + 1).min(self.loud.len())];
            part.iter().copied().max().unwrap_or(0)
        }).collect();
        Some((self.frames as i64 / 48, bars))
    }
}

/// 0 to 100, as an ear hears it
pub fn level(frames: &[i16]) -> u8 {
    let mean = frames.iter().map(|&f| (f as f32).powi(2)).sum::<f32>() / frames.len().max(1) as f32;
    let db = 10.0 * (mean / 32768f32.powi(2)).max(1e-9).log10();
    ((db + 55.0) * 2.0).clamp(0.0, 100.0) as u8
}
