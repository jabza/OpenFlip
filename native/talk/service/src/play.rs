// Plays voice messages, music and films, and records. Each has a thread of its
// own, because sound can't wait for a page of chats. A film follows its sound.
use crate::film::Film as Index;
use crate::picture::View;
use crate::screen::Screen;
use crate::sound::{Card, FRAME, Out, Silence, Unpacker, Voice};
use std::collections::VecDeque;
use std::ffi::c_int;
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{Receiver, RecvTimeoutError, Sender, channel};
use std::time::{Duration, Instant};
use symphonia::core::codecs::CodecParameters;
use symphonia::core::codecs::audio::{AudioDecoder, AudioDecoderOptions, well_known::CODEC_ID_OPUS};
use symphonia::core::formats::{FormatOptions, FormatReader, SeekMode, SeekTo, TrackType, probe::Hint};
use symphonia::core::io::MediaSourceStream;
use symphonia::core::meta::MetadataOptions;
use symphonia::core::packet::Packet;
use symphonia::core::units::{Time, TimeBase};

/// What the thread tells. Times are in milliseconds.
#[derive(Debug, Clone, PartialEq)]
pub enum Tell {
    Plays { ms: i64, length: i64, paused: bool },
    Shown { w: usize, h: usize, slot: usize },
    Over,
    Listens { ms: i64, level: u8 },
    Kept { ms: i64, bars: Vec<u8> },
    Failed,
}
pub enum Ask { Pause(bool), From(i64), View(Option<View>), Stop }

// --- films ---

#[repr(C)]
#[derive(Clone, Copy)]
struct RawPicture { luma: *const u8, chroma: *const u8, stride: c_int, width: c_int, height: c_int, index: c_int, when: i64 }
#[repr(C)]
struct Scale { width: c_int, height: c_int, left: f64, top: f64, across: f64, down: f64, out_width: c_int, out_height: c_int, pairs: bool, hd: bool, full: bool }
enum Film {}
enum Scaler {}
unsafe extern "C" {
    fn film_there() -> bool;
    fn film_open(width: c_int, height: c_int) -> *mut Film;
    fn film_close(f: *mut Film);
    fn film_room(f: *mut Film) -> bool;
    fn film_put(f: *mut Film, data: *const u8, bytes: u32, when: i64) -> bool;
    fn film_end(f: *mut Film) -> bool;
    fn film_jump(f: *mut Film) -> bool;
    fn film_take(f: *mut Film, timeout: c_int, out: *mut RawPicture) -> c_int;
    fn film_give(f: *mut Film, index: c_int);
    fn film_scaler_new(how: *const Scale) -> *mut Scaler;
    fn film_scaler_free(s: *mut Scaler);
    fn film_scaler_run(s: *mut Scaler, plane: *const *const u8, stride: *const c_int, out: *mut u16);
}

/// A coded film goes in and pictures come out. The phone's chip, or the test's own.
pub trait Chip: Send {
    fn room(&mut self) -> bool;
    fn put(&mut self, data: &[u8], when: i64) -> bool;
    fn end(&mut self);
    fn jump(&mut self) -> bool;
    fn take(&mut self) -> Took;
    fn draw(&mut self, view: &View, turn: usize, out: &mut [u16]);
    fn drop_picture(&mut self);
}
#[derive(Debug, PartialEq)]
pub enum Took { Picture(i64), Nothing, End, Failed }

struct Venus { film: *mut Film, held: Option<RawPicture>, scaler: *mut Scaler, made_for: (c_int, c_int, usize, View), flat: Vec<u16>, fit: (usize, usize) }
unsafe impl Send for Venus {}
/// The chip's driver starts when somebody first wants a film. A file in our folder in
/// /run says so, and openflip-talk-film.path sees it.
fn start_chip() -> bool {
    static TRIED: AtomicBool = AtomicBool::new(false);
    let Some(run) = std::env::var_os("RUNTIME_DIRECTORY") else { return false };
    if !Path::new("/sys/firmware/devicetree/base/soc@0/video-codec@1d00000").exists() || TRIED.swap(true, Ordering::Relaxed) { return false; }
    let wish = Path::new(&run).join("film");
    if let Err(e) = std::fs::write(&wish, "") { log::error!("{e}"); return false; }
    let there = (0..60).any(|_| { std::thread::sleep(Duration::from_millis(100)); unsafe { film_there() } });
    let _ = std::fs::remove_file(&wish);
    if !there { log::warn!("No chip for films"); }
    there
}

impl Venus {
    fn open(w: i32, h: i32) -> Option<Venus> {
        if !unsafe { film_there() } && !start_chip() { return None; }
        let film = unsafe { film_open(w, h) };
        (!film.is_null()).then(|| Venus { film, held: None, scaler: std::ptr::null_mut(), made_for: (0, 0, 0, View { width: 0, height: 0, zoom: 1, x: 0, y: 0, turned: false }), flat: vec![], fit: (0, 0) })
    }
}
impl Chip for Venus {
    fn room(&mut self) -> bool { unsafe { film_room(self.film) } }
    fn put(&mut self, data: &[u8], when: i64) -> bool { unsafe { film_put(self.film, data.as_ptr(), data.len() as u32, when) } }
    fn end(&mut self) { unsafe { film_end(self.film); } }
    fn jump(&mut self) -> bool { self.held = None; unsafe { film_jump(self.film) } }
    fn take(&mut self) -> Took {
        self.drop_picture();
        let mut p = RawPicture { luma: std::ptr::null(), chroma: std::ptr::null(), stride: 0, width: 0, height: 0, index: -1, when: 0 };
        match unsafe { film_take(self.film, 0, &mut p) } { 1 => { self.held = Some(p); Took::Picture(p.when) } 2 => Took::End, 0 => Took::Nothing, _ => Took::Failed }
    }
    fn draw(&mut self, v: &View, turn: usize, out: &mut [u16]) {
        let Some(p) = self.held else { return };
        let quarters = (turn + v.turned as usize) % 4;
        if self.made_for != (p.width, p.height, quarters, *v) {
            let (sw, sh) = if quarters % 2 == 1 { (v.height, v.width) } else { (v.width, v.height) };
            let f = (sw as f32 / p.width as f32).min(sh as f32 / p.height as f32);
            self.fit = (((p.width as f32 * f) as usize & !1).clamp(2, sw), ((p.height as f32 * f) as usize & !1).clamp(2, sh));
            self.flat = vec![0; self.fit.0 * self.fit.1];
            let how = Scale { width: p.width, height: p.height, left: 0.0, top: 0.0, across: p.width as f64, down: p.height as f64,
                              out_width: self.fit.0 as c_int, out_height: self.fit.1 as c_int, pairs: true, hd: p.height.min(p.width) >= 720, full: false };
            unsafe { if !self.scaler.is_null() { film_scaler_free(self.scaler); } self.scaler = film_scaler_new(&how); }
            self.made_for = (p.width, p.height, quarters, *v);
        }
        if self.scaler.is_null() { return; }
        let planes = [p.luma, p.chroma, std::ptr::null()];
        let strides = [p.stride, p.stride, 0];
        unsafe { film_scaler_run(self.scaler, planes.as_ptr(), strides.as_ptr(), self.flat.as_mut_ptr()); }
        place(&self.flat, self.fit.0, self.fit.1, quarters, v, out);
    }
    fn drop_picture(&mut self) { if let Some(p) = self.held.take() { unsafe { film_give(self.film, p.index) } } }
}
impl Drop for Venus { fn drop(&mut self) { unsafe { if !self.scaler.is_null() { film_scaler_free(self.scaler); } film_close(self.film); } } }

/// In the middle of the black screen, turned to the right by so many quarters
pub fn place(flat: &[u16], w: usize, h: usize, quarters: usize, v: &View, out: &mut [u16]) {
    let (sw, sh) = if quarters % 2 == 1 { (v.height, v.width) } else { (v.width, v.height) };
    let (ox, oy) = ((sw - w) / 2, (sh - h) / 2);
    out.fill(0);
    if quarters == 0 {
        for (y, row) in flat.chunks_exact(w).enumerate() { let at = (oy + y) * v.width + ox; out[at..at + w].copy_from_slice(row); }
        return;
    }
    // In small squares, or each pixel would be in another line of the cache.
    for by in (0..h).step_by(16) { for bx in (0..w).step_by(16) {
        for y in by..(by + 16).min(h) { for x in bx..(bx + 16).min(w) {
            let (px, py) = (ox + x, oy + y);
            let at = match quarters { 1 => px * v.width + v.width - 1 - py, 2 => (v.height - 1 - py) * v.width + v.width - 1 - px, _ => (v.height - 1 - px) * v.width + py };
            out[at] = flat[y * w + x];
        } }
    } }
}

// --- playing ---

enum Ear { Opus(Unpacker), Other(Box<dyn AudioDecoder>) }
struct Sound { track: u32, base: TimeBase, ear: Ear, channels: usize, rate: u32, skip: i64 }
struct Sight { film: Index, next: usize, chip: Box<dyn Chip> }

pub struct Player { ask: Sender<Ask>, pub film: bool }
pub type OpenChip = fn(i32, i32) -> Option<Box<dyn Chip>>;
pub fn venus(w: i32, h: i32) -> Option<Box<dyn Chip>> { Venus::open(w, h).map(|v| Box::new(v) as Box<dyn Chip>) }

fn ms(base: TimeBase, t: symphonia::core::units::Timestamp) -> i64 { base.calc_time_saturating(t).as_millis() as i64 }

fn open(path: &Path) -> Option<Box<dyn FormatReader>> {
    let file = MediaSourceStream::new(Box::new(std::fs::File::open(path).ok()?), Default::default());
    symphonia::default::get_probe().probe(&Hint::new(), file, FormatOptions::default(), MetadataOptions::default()).ok()
}

impl Player {
    pub fn start(path: PathBuf, from: i64, view: Option<View>, screen: Option<Arc<Screen>>, chip: OpenChip, tell: impl Fn(Tell) + Send + 'static) -> Player {
        let (ask, asked) = channel();
        let film = view.is_some();
        std::thread::Builder::new().name("play".into()).spawn(move || {
            let end = match Work::new(&path, view, screen, chip) { Some(mut w) => w.run(from, asked, &tell), None => Tell::Failed };
            tell(end);
        }).ok();
        Player { ask, film }
    }
    pub fn ask(&self, ask: Ask) { let _ = self.ask.send(ask); }
}
impl Drop for Player { fn drop(&mut self) { self.ask(Ask::Stop); } }

struct Work {
    sound: Option<(Box<dyn FormatReader>, Sound)>, sight: Option<Sight>, out: Box<dyn Out>, rate: u32, channels: usize, length: i64,
    heard: VecDeque<Packet>, read_all: bool,
    frames: Vec<i16>, at: usize,        // Decoded sound that the card didn't take yet
    recent: VecDeque<i16>,              // What it took last, which a pause brings back
    base_ms: i64, given: i64,           // The moment of the first frame since the start or a jump, and how many followed
    due: Option<i64>,                   // When the picture that is held has its turn
    film_over: bool, flushed: bool,
    view: Option<View>, screen: Option<Arc<Screen>>, sample: Vec<u8>, coded: Vec<u8>, samples: Vec<i16>,
    fresh: bool,                        // The next picture is shown at once, as after a jump
}

impl Work {
    fn new(path: &Path, view: Option<View>, screen: Option<Arc<Screen>>, chip: OpenChip) -> Option<Work> {
        let mut length = 0;
        let (mut sound, mut sight) = (None, None);
        if let Some(format) = open(path) {
            let found = format.default_track(TrackType::Audio).and_then(|t| {
                let (Some(CodecParameters::Audio(p)), Some(base)) = (&t.codec_params, t.time_base) else { return None };
                let opus = p.codec == CODEC_ID_OPUS;
                let channels = p.channels.as_ref().map_or(1, |c| c.count()).clamp(1, 2);
                let ear = if opus { Ear::Opus(Unpacker::new(channels)?) } else { Ear::Other(symphonia::default::get_codecs().make_audio_decoder(p, &AudioDecoderOptions::default()).ok()?) };
                length = t.duration.and_then(|d| base.calc_duration(d)).map_or(0, |t| t.as_millis() as i64);
                Some(Sound { track: t.id, base, ear, channels, rate: if opus { 48000 } else { p.sample_rate.unwrap_or(44100) }, skip: i64::MIN })
            });
            sound = found.map(|s| (format, s));
        }
        // It reads the pictures by itself: symphonia doesn't know which ones a player can start at.
        if view.is_some() && let Some(film) = Index::open(path) && let Some(chip) = chip(film.width as i32, film.height as i32) {
            length = length.max(film.length);
            sight = Some(Sight { film, next: 0, chip });
        }
        if sound.is_none() && sight.is_none() { return None; }
        let (channels, rate) = sound.as_ref().map_or((1, 8000), |s: &(_, Sound)| (s.1.channels, s.1.rate));
        let out: Box<dyn Out> = match sound.as_ref().and_then(|_| Card::play(channels, rate)) { Some(c) => Box::new(c), None => Box::new(Silence::new(channels, rate)) };
        Some(Work { sound, sight, out, rate, channels, length, heard: VecDeque::new(), read_all: false, frames: vec![], at: 0, recent: VecDeque::new(), base_ms: 0, given: 0,
                    due: None, film_over: false, flushed: false, view, screen, sample: vec![], coded: vec![], samples: vec![], fresh: true })
    }

    fn now(&mut self) -> i64 { let w = self.out.waiting(); self.base_ms + (self.given - w).max(0) * 1000 / self.rate as i64 }

    fn jump(&mut self, to: i64) -> bool {
        let to = to.clamp(0, (self.length - 200).max(0));
        self.out.stop();
        let Some(time) = Time::try_from_secs_f64(to as f64 / 1000.0) else { return false };
        if let Some((format, s)) = &mut self.sound {
            if format.seek(SeekMode::Accurate, SeekTo::Time { time, track_id: Some(s.track) }).is_err() && to != 0 { return false; }
            s.skip = to;
            match &mut s.ear { Ear::Opus(u) => u.forget(), Ear::Other(d) => d.reset() }
        }
        self.heard.clear(); self.frames.clear(); self.recent.clear();
        (self.at, self.base_ms, self.given, self.due, self.read_all, self.film_over, self.flushed, self.fresh) = (0, to, 0, None, false, false, false, true);
        // Sound goes on right there. A film has to start at the last whole picture before.
        if let Some(s) = &mut self.sight { s.next = s.film.start_for(to); if !s.chip.jump() { self.sight = None; } }
        true
    }

    fn read(&mut self) {
        let Some((format, s)) = &mut self.sound else { return };
        while !self.read_all && self.heard.len() < 6 {
            match format.next_packet() { Ok(Some(p)) => if p.track_id == s.track { self.heard.push_back(p) }, _ => self.read_all = true }
        }
    }

    fn hear(&mut self) {
        let Some((_, s)) = &mut self.sound else {
            // No sound in it, so silence keeps the time.
            if !self.film_over { let quiet = [0i16; 800]; self.given += self.out.write(&quiet) as i64; }
            return;
        };
        for _ in 0..8 {
            if self.at < self.frames.len() {
                let n = self.out.write(&self.frames[self.at..]);
                if n == 0 { return; }
                self.recent.extend(&self.frames[self.at..self.at + n * self.channels]);
                let over = self.recent.len().saturating_sub(self.rate as usize / 2 * self.channels);
                self.recent.drain(..over);
                self.at += n * self.channels;
                self.given += n as i64;
                continue;
            }
            self.frames.clear();
            self.at = 0;
            let Some(p) = self.heard.pop_front() else {
                if self.read_all { self.out.over(); if self.sight.is_some() && !self.film_over { let quiet = vec![0i16; self.channels * 480]; self.given += self.out.write(&quiet) as i64; } }
                return;
            };
            match &mut s.ear {
                Ear::Opus(u) => { u.read(&p.data, &mut self.frames); }
                Ear::Other(d) => if let Ok(b) = d.decode(&p) {
                    let n = b.num_planes().max(1);
                    b.copy_to_vec_interleaved(&mut self.samples);
                    // Of five or more, the first two
                    if n == self.channels { self.frames.extend(&self.samples); } else { for f in self.samples.chunks_exact(n) { self.frames.extend(&f[..self.channels.min(n)]); } }
                },
            }
            if s.skip != i64::MIN {
                // A jump lands a little before the moment.
                let early = (s.skip - ms(s.base, p.pts)) * self.rate as i64 / 1000 * self.channels as i64;
                let cut = early.clamp(0, self.frames.len() as i64) as usize / self.channels * self.channels;
                self.frames.drain(..cut);
                if !self.frames.is_empty() { s.skip = i64::MIN; }
            }
        }
    }

    /// Whether something was shown or is about to be
    fn see(&mut self, now: i64, tell: &dyn Fn(Tell)) {
        let Some(s) = &mut self.sight else { self.film_over = true; return };
        while s.next < s.film.samples.len() && s.chip.room() {
            let (i, at) = (s.next, &s.film.samples[s.next]);
            s.next += 1;
            if at.size > 4 << 20 || !s.film.read(i, &mut self.sample) { self.sight = None; return; }
            s.film.annex.write(&self.sample, at.key, &mut self.coded);
            if !s.chip.put(&self.coded, at.when) { self.sight = None; return; }
        }
        if s.next == s.film.samples.len() && !self.flushed { s.chip.end(); self.flushed = true; }
        for _ in 0..8 {
            if self.due.is_none() {
                match s.chip.take() {
                    Took::Picture(when) => self.due = Some(when / 1000),
                    Took::Nothing => return,
                    Took::End => { self.film_over = true; return; }
                    Took::Failed => { self.sight = None; return; }
                }
            }
            let due = self.due.unwrap();
            // Right after a jump they come from before the moment.
            if due < self.base_ms - 20 { self.due = None; continue; }
            if due > now + 4 && !self.fresh { return; }
            self.due = None;
            if now - due > 150 && !self.fresh { continue; } // Late. The next one may be in time.
            self.fresh = false;
            if let (Some(v), Some(screen)) = (&self.view, &self.screen) {
                let slot = screen.next();
                s.chip.draw(v, s.film.turn, &mut screen.slot(slot)[..v.width * v.height]);
                tell(Tell::Shown { w: v.width, h: v.height, slot });
            }
            s.chip.drop_picture();
        }
    }

    fn run(&mut self, from: i64, asked: Receiver<Ask>, tell: &dyn Fn(Tell)) -> Tell {
        let mut paused = false;
        let mut told: Option<(i64, Instant)> = None;
        let mut goes = None; // An arrow that is held asks often, and only the last moment counts.
        if from > 0 { self.jump(from); }
        loop {
            let wait = if goes.is_some() { Duration::ZERO } else if paused && !self.fresh { Duration::from_secs(3600) } else if self.sight.is_some() && !self.film_over { Duration::from_millis(6) } else { Duration::from_millis(40) };
            match asked.recv_timeout(wait) {
                Ok(Ask::Stop) | Err(RecvTimeoutError::Disconnected) => { self.out.stop(); return Tell::Over; }
                Ok(Ask::Pause(p)) => if p != paused {
                    let now = self.now();
                    paused = p;
                    // The mixer can't hold sound back. So let it go, and take it up from there.
                    if p { self.out.stop(); self.resume_at(now); }
                    told = None;
                },
                Ok(Ask::From(to)) => { goes = Some(to); continue; }
                Ok(Ask::View(v)) => { if let Some(v) = v { self.view = Some(v); self.fresh = paused; if paused { let now = self.now(); self.jump(now); } } }
                Err(RecvTimeoutError::Timeout) => if let Some(to) = goes.take() { self.jump(to); told = None; },
            }
            self.read();
            if !paused { self.hear(); }
            let now = self.now();
            if !paused || self.fresh { self.see(now, tell); }
            let sound_over = self.sound.is_none() || (self.read_all && self.heard.is_empty() && self.at >= self.frames.len() && self.out.waiting() == 0);
            if sound_over && (self.sight.is_none() || self.film_over) && !paused { return Tell::Over; }
            let now = if self.length > 0 { now.min(self.length) } else { now };
            if told.is_none_or(|(at, when)| !paused && (when.elapsed() > Duration::from_millis(250) || now < at)) {
                tell(Tell::Plays { ms: now, length: self.length, paused });
                told = Some((now, Instant::now()));
            }
        }
    }

    /// What was given but not heard is given again.
    fn resume_at(&mut self, now: i64) {
        let lost = (self.given - (now - self.base_ms) * self.rate as i64 / 1000).max(0) as usize * self.channels;
        let mut back: Vec<i16> = self.recent.range(self.recent.len() - lost.min(self.recent.len())..).copied().collect();
        back.extend(&self.frames[self.at..]);
        (self.frames, self.at, self.base_ms, self.given) = (back, 0, now, 0);
        self.recent.clear();
    }
}

/// Some moments of a film in this size, one every so often, and the first at once. For
/// the small picture in a chat and the short films to choose from.
pub fn stills(path: &Path, w: usize, h: usize, count: usize, every: i64, chip: OpenChip) -> Vec<Vec<u16>> {
    let (mut all, end) = (vec![], Instant::now() + Duration::from_secs(4));
    let Some(film) = Index::open(path) else { return all };
    let Some(mut chip) = chip(film.width as i32, film.height as i32) else { return all };
    let view = View { width: w, height: h, zoom: 1, x: 50, y: 50, turned: false };
    let (mut next, mut flushed, mut sample, mut coded) = (0, false, vec![], vec![]);
    while all.len() < count && Instant::now() < end {
        while next < film.samples.len() && chip.room() {
            let s = &film.samples[next];
            if s.size > 4 << 20 || !film.read(next, &mut sample) { return all; }
            film.annex.write(&sample, s.key, &mut coded);
            if !chip.put(&coded, s.when) { return all; }
            next += 1;
        }
        if next == film.samples.len() && !std::mem::replace(&mut flushed, true) { chip.end(); }
        match chip.take() {
            Took::Picture(when) => {
                if when / 1000 >= all.len() as i64 * every { let mut out = vec![0; w * h]; chip.draw(&view, film.turn, &mut out); all.push(out); }
                chip.drop_picture();
            }
            Took::Nothing => std::thread::sleep(Duration::from_millis(3)),
            Took::End | Took::Failed => break,
        }
    }
    all
}
/// How a film stands upright, and how long it is
pub fn measure(path: &Path) -> Option<(usize, usize, i64)> {
    let f = Index::open(path)?;
    Some(if f.turn % 2 == 1 { (f.height, f.width, f.length) } else { (f.width, f.height, f.length) })
}

#[cfg(test)]
pub fn length(path: &Path) -> Option<i64> {
    let f = open(path)?;
    f.tracks().iter().filter_map(|t| Some(t.time_base?.calc_duration(t.duration?)?.as_millis() as i64)).max()
}

// --- recording ---

pub struct Recorder { ask: Sender<()> }
impl Recorder {
    pub fn start(path: PathBuf, mp4: bool, tell: impl Fn(Tell) + Send + 'static) -> Recorder {
        let (ask, asked) = channel::<()>();
        std::thread::Builder::new().name("record".into()).spawn(move || {
            let (Some(mut card), Some(mut voice)) = (Card::listen(), Voice::new(&path, mp4)) else { tell(Tell::Failed); return };
            let mut frames = [0i16; FRAME];
            loop {
                match asked.try_recv() { Ok(()) => break, Err(std::sync::mpsc::TryRecvError::Disconnected) => return, _ => {} }
                if !card.read(&mut frames) || !voice.add(&frames) { tell(Tell::Failed); return; }
                if voice.loud.len() % 5 == 0 { tell(Tell::Listens { ms: voice.ms(), level: *voice.loud.iter().rev().take(5).max().unwrap_or(&0) }); }
                if voice.ms() >= 15 * 60 * 1000 { break; }
            }
            drop(card);
            tell(voice.end().map_or(Tell::Failed, |(ms, bars)| Tell::Kept { ms, bars }));
        }).ok();
        Recorder { ask }
    }
    pub fn stop(&self) { let _ = self.ask.send(()); }
}

#[cfg(test)]
pub mod tests {
    use super::*;
    use std::process::Command;
    use std::sync::Mutex;

    pub fn made(name: &str, how: &[&str]) -> PathBuf {
        let path = std::env::temp_dir().join(format!("openflip-fc-{}-{name}", std::process::id()));
        let ok = Command::new("ffmpeg").args(["-v", "error", "-y"]).args(how).arg(&path).status().is_ok_and(|s| s.success());
        assert!(ok, "ffmpeg is needed for this test");
        path
    }
    const TONE: [&str; 4] = ["-f", "lavfi", "-i", "sine=frequency=440:duration=3"];
    const FILM: [&str; 17] = ["-f", "lavfi", "-i", "testsrc=size=320x180:rate=25:duration=3", "-f", "lavfi", "-i", "sine=duration=3", "-c:v", "libx264", "-pix_fmt", "yuv420p", "-g", "25", "-c:a", "aac", "-shortest"];

    /// Gives each picture back two later, in the order in which they are shown.
    struct Fake { waiting: Vec<i64>, over: bool, puts: Arc<Mutex<Vec<(i64, bool)>>> }
    impl Chip for Fake {
        fn room(&mut self) -> bool { self.waiting.len() < 6 }
        fn put(&mut self, data: &[u8], when: i64) -> bool {
            assert!(data.starts_with(&[0, 0, 0, 1]));
            self.puts.lock().unwrap().push((when, data[4] & 31 == 7));
            self.waiting.push(when); self.waiting.sort(); true
        }
        fn end(&mut self) { self.over = true; }
        fn jump(&mut self) -> bool { self.waiting.clear(); self.over = false; true }
        fn take(&mut self) -> Took {
            if self.waiting.len() > 4 || (self.over && !self.waiting.is_empty()) { Took::Picture(self.waiting.remove(0)) } else if self.over { Took::End } else { Took::Nothing }
        }
        fn draw(&mut self, v: &View, _: usize, out: &mut [u16]) { assert_eq!(out.len(), v.width * v.height); out.fill(7); }
        fn drop_picture(&mut self) {}
    }

    fn play(path: PathBuf, from: i64, view: Option<View>, chip: OpenChip, asks: &[(u64, Ask)]) -> (Vec<(Instant, Tell)>, Instant) where {
        let (tx, rx) = channel();
        let start = Instant::now();
        let p = Player::start(path, from, view, view.map(|_| Arc::new(Screen::new().unwrap())), chip, move |t| { let _ = tx.send((Instant::now(), t)); });
        let mut all = vec![];
        let mut asks = asks.iter();
        let mut ask = asks.next();
        loop {
            if let Some((at, a)) = ask && start.elapsed() >= Duration::from_millis(*at) {
                p.ask(match a { Ask::Pause(x) => Ask::Pause(*x), Ask::From(x) => Ask::From(*x), Ask::View(v) => Ask::View(*v), Ask::Stop => Ask::Stop });
                ask = asks.next();
            }
            match rx.recv_timeout(Duration::from_millis(20)) {
                Ok(t) => { let over = matches!(t.1, Tell::Over | Tell::Failed); all.push(t); if over { return (all, start); } }
                Err(RecvTimeoutError::Timeout) => assert!(start.elapsed() < Duration::from_secs(12), "it never ends"),
                Err(_) => return (all, start),
            }
        }
    }
    fn nothing(_: i32, _: i32) -> Option<Box<dyn Chip>> { None }
    fn moments(all: &[(Instant, Tell)]) -> Vec<(i64, i64, bool)> { all.iter().filter_map(|(_, t)| if let Tell::Plays { ms, length, paused } = t { Some((*ms, *length, *paused)) } else { None }).collect() }

    #[test]
    fn sounds_of_every_kind() {
        for (name, how) in [("voice.ogg", vec!["-c:a", "libopus", "-ar", "48000", "-ac", "1"]), ("song.mp3", vec!["-c:a", "libmp3lame"]), ("note.m4a", vec!["-c:a", "aac", "-ac", "2"])] {
            let path = made(name, &[&TONE[..], &how].concat());
            let (all, start) = play(path.clone(), 2000, None, nothing, &[]);
            assert_eq!(all.last().unwrap().1, Tell::Over, "{name}");
            let m = moments(&all);
            assert!((1990..2100).contains(&m[0].0) && (2900..3200).contains(&m[0].1), "{name}: {m:?}");
            assert!(m.windows(2).all(|w| w[1].0 >= w[0].0) && m.last().unwrap().0 > 2650, "{name}: {m:?}");
            assert!((700..1600).contains(&start.elapsed().as_millis()), "{name}: {:?}", start.elapsed());
            std::fs::remove_file(path).unwrap();
        }
    }

    #[test]
    fn pausing_loses_nothing() {
        let path = made("pause.ogg", &[&TONE[..], &["-c:a", "libopus"]].concat());
        let (all, start) = play(path.clone(), 1500, None, nothing, &[(500, Ask::Pause(true)), (1000, Ask::Pause(false))]);
        let m = moments(&all);
        let held = m.iter().find(|m| m.2).unwrap();
        assert!((1850..2100).contains(&held.0), "{m:?}");
        assert!((1850..2400).contains(&start.elapsed().as_millis()), "{:?} {m:?}", start.elapsed());
        std::fs::remove_file(path).unwrap();
    }

    #[test]
    fn a_film_follows_its_sound_and_jumps() {
        static PUTS: std::sync::OnceLock<Arc<Mutex<Vec<(i64, bool)>>>> = std::sync::OnceLock::new();
        fn chip(w: i32, h: i32) -> Option<Box<dyn Chip>> { assert_eq!((w, h), (320, 180)); Some(Box::new(Fake { waiting: vec![], over: false, puts: PUTS.get_or_init(Default::default).clone() })) }
        let path = made("film.mp4", &FILM);
        let view = View { width: 240, height: 320, zoom: 1, x: 50, y: 50, turned: true };
        let (all, start) = play(path.clone(), 0, Some(view), chip, &[(600, Ask::From(2100))]);
        assert_eq!(all.last().unwrap().1, Tell::Over);
        let shown: Vec<_> = all.iter().filter(|t| matches!(t.1, Tell::Shown { w: 240, h: 320, .. })).map(|t| t.0.duration_since(start).as_millis()).collect();
        // 25 a second, for 0.6 and 0.9 seconds
        assert!((30..45).contains(&shown.len()), "{} {shown:?}", shown.len());
        let m = moments(&all);
        assert!(m.iter().any(|m| m.0 < 700) && m.iter().any(|m| m.0 >= 2100) && m.iter().all(|m| !(900..2050).contains(&m.0)), "{m:?}");
        // After the jump it begins with a key picture, which has the settings before it.
        let puts = PUTS.get().unwrap().lock().unwrap().clone();
        let at = puts.windows(2).position(|w| w[1].0 > w[0].0 + 500_000).unwrap() + 1;
        assert!(puts[0].1 && puts[at].1 && puts[at].0 <= 2_100_000, "{:?}", &puts[at - 1..at + 2]);
        assert!((1400..2300).contains(&start.elapsed().as_millis()), "{:?}", start.elapsed());
        std::fs::remove_file(path).unwrap();
    }

    #[test]
    fn some_moments_of_a_film() {
        fn chip(_: i32, _: i32) -> Option<Box<dyn Chip>> { Some(Box::new(Fake { waiting: vec![], over: false, puts: Default::default() })) }
        let path = made("stills.mp4", &FILM);
        assert_eq!(measure(&path).map(|m| (m.0, m.1)), Some((320, 180)));
        assert_eq!(stills(&path, 108, 80, 1, 0, chip), [vec![7; 108 * 80]]);
        assert_eq!(stills(&path, 20, 10, 30, 125, chip).len(), 24);
        assert!(stills(&path, 20, 10, 30, 125, nothing).is_empty());
        let _ = std::fs::remove_file(path);
    }

    #[test]
    fn a_film_without_a_chip_is_its_sound_and_rubbish_is_nothing() {
        let path = made("sound.mp4", &FILM);
        let view = View { width: 240, height: 320, zoom: 1, x: 50, y: 50, turned: false };
        let (all, _) = play(path.clone(), 2500, Some(view), nothing, &[]);
        assert!(all.last().unwrap().1 == Tell::Over && !all.iter().any(|t| matches!(t.1, Tell::Shown { .. })));
        let mut bytes = std::fs::read(&path).unwrap();
        for i in (40..bytes.len()).step_by(97) { bytes[i] ^= 0xff; }
        std::fs::write(&path, &bytes).unwrap();
        let _ = play(path.clone(), 2500, Some(view), nothing, &[(1500, Ask::Stop)]);
        std::fs::write(&path, b"nothing at all").unwrap();
        assert_eq!(play(path.clone(), 0, None, nothing, &[]).0.last().unwrap().1, Tell::Failed);
        std::fs::remove_file(path).unwrap();
    }

    #[test]
    fn a_voice_message_can_be_heard_elsewhere() {
        for (mp4, codec) in [(false, "opus"), (true, "aac")] {
        let path = std::env::temp_dir().join(format!("openflip-fc-{}-mine-{codec}", std::process::id()));
        let mut v = Voice::new(&path, mp4).unwrap();
        for i in 0..100 { let f: Vec<i16> = (0..FRAME).map(|k| (((i * FRAME + k) as f32 * 0.05).sin() * if i < 50 { 300.0 } else { 9000.0 }) as i16).collect(); assert!(v.add(&f)); }
        let (ms, bars) = v.end().unwrap();
        assert_eq!((ms, bars.len()), (2000, 64));
        assert!(bars[10] + 20 < bars[50], "{bars:?}");
        let out = Command::new("ffprobe").args(["-v", "error", "-show_entries", "stream=codec_name,channels:format=duration", "-of", "csv=p=0"]).arg(&path).output().unwrap();
        let text = String::from_utf8(out.stdout).unwrap();
        assert!(text.contains(&format!("{codec},1")) && text.lines().last().unwrap().parse::<f32>().is_ok_and(|s| (1.98..2.04).contains(&s)), "{text}");
        assert!((1980..2040).contains(&length(&path).unwrap()));
        // The owner listens to it before it goes.
        assert!(play(path.clone(), 0, None, nothing, &[]).0.last().is_some_and(|t| t.1 == Tell::Over), "{codec}");
        std::fs::remove_file(path).unwrap();
        }
    }

    #[test]
    fn turned_pictures_have_their_top_at_the_right() {
        let v = View { width: 4, height: 6, zoom: 1, x: 0, y: 0, turned: true };
        let mut out = vec![9; 24];
        place(&(1..=12).collect::<Vec<u16>>(), 6, 2, 1, &v, &mut out);
        assert_eq!(&out[..4], &[0, 7, 1, 0]);
        assert_eq!(&out[20..], &[0, 12, 6, 0]);
        let v = View { width: 2, height: 1, zoom: 1, x: 0, y: 0, turned: false };
        let mut out = vec![9; 2];
        place(&[1, 2], 2, 1, 2, &v, &mut out);
        assert_eq!(out, [2, 1]);
        place(&[1, 2], 1, 2, 3, &v, &mut out);
        assert_eq!(out, [1, 2]);
    }
}
