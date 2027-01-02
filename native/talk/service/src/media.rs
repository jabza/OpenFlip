// Pictures, sounds and films: loading and sending them, showing them and letting
// them be heard. The files stay in a folder that only this service can read. The
// screens get small pictures as plain pixels in files, and large ones in memory.
use super::*;
use crate::net::Got;
use crate::picture::{self, Picture, View};
use crate::play::{self, Ask as Tune, Player, Recorder, Tell};
use crate::screen::Screen;
use serde::{Deserialize, Serialize};
use std::collections::VecDeque;
use std::fs;
use std::io::{Read, Seek, Write};
use std::os::fd::OwnedFd;

pub enum Done {
    Small(i64, Option<(i64, i64)>),
    Opened(u64, Option<Arc<Picture>>),
    Drawn(u64, usize, usize, usize),
    Said(u64, Tell),
    Recorded(u64, Tell),
    Picked(u64, Option<Box<Picked>>),
}

/// What is about to be sent. A film stays in its file.
pub enum Picked { Photo(picture::Made), Film { w: i64, h: i64, ms: i64, bytes: i64 } }

/// What a network wants to know of a file that was made here. It's kept with the message.
#[derive(Default, Serialize, Deserialize)]
pub struct Made { pub size: (i64, i64), #[serde(default)] pub bars: Vec<u8> }
impl Made {
    pub fn from(words: &[u8]) -> Made { serde_json::from_slice(words).unwrap_or_default() }
    fn words(&self) -> Vec<u8> { serde_json::to_vec(self).unwrap_or_default() }
}

const AT_ONCE: usize = 2;
const BY_ITSELF: i64 = 3 << 20; // Larger ones wait for the owner
const SMALLER: u64 = 1 << 20;   // A smaller picture of something
const LARGEST: u64 = 2 << 30;
const ROOM: u64 = 48 << 20;     // stays free on the phone
const SMALL_ONES: usize = 400;  // of up to 42 KB each
pub const PICKED: i64 = -1;     // TALK_PICK, a photo or film that isn't sent yet

#[derive(Default)]
struct Audio { message: i64, paused: bool, recording: bool, recorded: bool, ms: i64, length: i64, level: u8 }

/// A file to load, or only the smaller picture of it
#[derive(Clone, Copy, PartialEq)]
struct Wish { id: i64, asked: bool, small: bool }

pub struct Media {
    dir: PathBuf, notes: mpsc::UnboundedSender<Note>,
    size: i64,
    queue: VecDeque<Wish>,
    coming: HashSet<(i64, bool)>,
    making: HashSet<i64>,              // small pictures
    then_play: i64,
    turn: u64,                         // Of players, recorders and views, so that an old one's words don't count
    player: Option<(u64, Player)>,
    recorder: Option<(u64, Recorder)>,
    voice: Option<(i64, Vec<u8>)>,     // Milliseconds and bars of the recorded one
    audio: Audio, told: bool,
    view: Option<(i64, View)>, view_turn: u64,
    open: Option<(i64, bool, Arc<Picture>)>, // The picture in front, and whether it's the real one
    drawing: bool, draw_again: bool,
    screen: Option<Arc<Screen>>, given: bool,
    shown: Option<(usize, usize, usize)>,
    picked: Option<Box<Picked>>, pick_turn: u64,
    pub chip: play::OpenChip,
}

fn free(dir: &Path) -> u64 {
    let Ok(path) = std::ffi::CString::new(dir.as_os_str().as_encoded_bytes()) else { return 0 };
    let mut s: libc::statvfs = unsafe { std::mem::zeroed() };
    if unsafe { libc::statvfs(path.as_ptr(), &mut s) } < 0 { 0 } else { s.f_bavail as u64 * s.f_frsize as u64 }
}

/// Written beside its place first, so that the screens never see half of it
fn write_small(path: &Path, pixels: &[u16]) -> bool {
    let (beside, bytes) = (path.with_extension("new"), pixels.iter().flat_map(|p| p.to_le_bytes()).collect::<Vec<u8>>());
    fs::File::create(&beside).and_then(|mut f| f.write_all(&bytes)).and_then(|_| fs::rename(&beside, path)).is_ok()
}

fn prune(dir: &Path) {
    let Ok(list) = fs::read_dir(dir) else { return };
    let mut all: Vec<_> = list.flatten().filter_map(|f| Some((f.metadata().ok()?.modified().ok()?, f.path()))).collect();
    if all.len() <= SMALL_ONES { return; }
    all.sort();
    for (_, path) in &all[..all.len() - SMALL_ONES * 3 / 4] { let _ = fs::remove_file(path); }
}

impl Media {
    pub fn new(dir: &Path, notes: mpsc::UnboundedSender<Note>) -> Media {
        for d in ["files", "small"] { let _ = fs::create_dir_all(dir.join(d)); }
        let mut size = 0;
        for f in fs::read_dir(dir.join("files")).into_iter().flatten().flatten() {
            if f.path().extension().is_some() { let _ = fs::remove_file(f.path()); } // What was on its way when the phone went off
            else { size += f.metadata().map_or(0, |m| m.len() as i64); }
        }
        Media { dir: dir.into(), notes, size, queue: VecDeque::new(), coming: HashSet::new(), making: HashSet::new(), then_play: 0, turn: 0, player: None, recorder: None,
                voice: None, audio: Audio::default(), told: true, view: None, view_turn: 0, open: None, drawing: false, draw_again: false, screen: None, given: false,
                shown: None, picked: None, pick_turn: 0, chip: play::venus }
    }
    pub fn file(&self, id: i64) -> PathBuf { self.dir.join("files").join(id.to_string()) }
    fn small(&self, id: i64) -> PathBuf { self.dir.join("small").join(id.to_string()) }
    /// The smaller picture that a network had beside the large one
    fn smaller(&self, id: i64) -> PathBuf { self.small(id).with_extension("got") }
    fn voice_file(&self) -> PathBuf { self.dir.join("files").join("voice.part") }
    fn picked_file(&self) -> PathBuf { self.dir.join("files").join("picked.part") }
    pub fn size(&self) -> i64 { self.size }
    pub fn busy(&self) -> bool { !self.coming.is_empty() || !self.queue.is_empty() }

    pub fn sounds(&self) -> bool { self.audio.recording || (self.player.is_some() && !self.audio.paused) }

    fn stop_player(&mut self) {
        self.player = None;
        if self.audio.message != 0 || self.audio.ms != 0 { self.audio.message = 0; self.audio.ms = 0; self.audio.length = self.voice.as_ref().map_or(0, |v| v.0); self.audio.paused = false; self.told = false; }
    }
    /// The shell is gone.
    pub fn stop_all(&mut self) {
        self.stop_player();
        self.drop_voice();
        self.close();
        self.given = false;
        self.drop_picked();
    }
    fn drop_picked(&mut self) { self.picked = None; self.pick_turn += 1; let _ = fs::remove_file(self.picked_file()); }
    fn drop_voice(&mut self) {
        self.recorder = None;
        self.voice = None;
        let _ = fs::remove_file(self.voice_file());
        self.audio = Audio { message: self.audio.message, paused: self.audio.paused, ms: self.audio.ms, length: self.audio.length, ..Audio::default() };
        self.told = false;
    }
    fn close(&mut self) {
        if self.player.as_ref().is_some_and(|p| p.1.film) { self.stop_player(); }
        (self.view, self.open, self.shown) = (None, None, None);
        self.view_turn += 1;
    }
    pub fn visible(&mut self, on: bool) { if !on { self.open = None; self.screen = None; self.given = false; } }

    pub fn drop(&mut self, id: i64) {
        if self.audio.message == id && id != 0 { self.stop_player(); }
        self.queue.retain(|q| q.id != id);
        if let Ok(m) = fs::metadata(self.file(id)) && fs::remove_file(self.file(id)).is_ok() { self.size -= m.len() as i64; }
        for p in [self.small(id), self.smaller(id)] { let _ = fs::remove_file(p); }
    }
    pub fn copy(&mut self, from: i64, to: i64) -> bool {
        let _ = fs::hard_link(self.small(from), self.small(to));
        if fs::hard_link(self.file(from), self.file(to)).is_err() { return false; }
        self.size += fs::metadata(self.file(to)).map_or(0, |m| m.len() as i64);
        true
    }
    /// All but those that still have to be sent
    pub fn tidy(&mut self, but: &[i64]) {
        self.stop_player();
        self.size = 0;
        for f in fs::read_dir(self.dir.join("files")).into_iter().flatten().flatten() {
            let Some(id) = f.file_name().to_str().and_then(|n| n.parse::<i64>().ok()) else { continue };
            if but.contains(&id) || fs::remove_file(f.path()).is_err() { self.size += f.metadata().map_or(0, |m| m.len() as i64); }
        }
    }
    /// What the screens have to hear about by now
    pub fn tick(&mut self, shell: &mut Shell) {
        if !self.told { self.say_audio(shell); }
        if let Some((w, h, slot)) = self.shown.take() && let Some(screen) = &self.screen {
            if !self.given { shell.give("screen", Some(screen.fd())); self.given = true; }
            shell.say(&format!("shown\n{w}\n{h}\n{slot}"));
        }
    }
    pub fn say_audio(&mut self, shell: &mut Shell) {
        let a = &self.audio;
        shell.say(&format!("audio\n{}\n{}\n{}\n{}\n{}\n{}\n{}", a.message, a.paused as u8, a.recording as u8, a.recorded as u8, a.ms, a.length, a.level));
        self.told = true;
    }

    fn screen(&mut self) -> Option<Arc<Screen>> {
        if self.screen.is_none() { self.screen = Screen::new().map_err(|e| log::error!("{e}")).ok().map(Arc::new); self.given = false; }
        self.screen.clone()
    }

    /// Opens the picture in front, or draws the part of it that's asked for.
    fn draw(&mut self) {
        let Some((id, view)) = self.view else { return };
        let Some((_, _, picture)) = self.open.clone().filter(|o| o.0 == id) else { return };
        if self.drawing { self.draw_again = true; return; }
        let Some(screen) = self.screen() else { return };
        self.drawing = true;
        let (notes, turn) = (self.notes.clone(), self.view_turn);
        tokio::task::spawn_blocking(move || {
            let slot = screen.next();
            picture.view(&view, &mut screen.slot(slot)[..view.width * view.height]);
            let _ = notes.send(Note::Media(Done::Drawn(turn, view.width, view.height, slot)));
        });
    }

    fn start_player(&mut self, id: i64, path: PathBuf, from: i64, film: bool) {
        self.turn += 1;
        let (turn, notes) = (self.turn, self.notes.clone());
        let view = if film { self.view.filter(|v| v.0 == id).map(|v| v.1) } else { None };
        let screen = view.and_then(|_| self.screen());
        self.player = Some((turn, Player::start(path, from, view, screen, self.chip, move |t| { let _ = notes.send(Note::Media(Done::Said(turn, t))); })));
        (self.audio.message, self.audio.paused, self.audio.ms) = (id, false, from);
        self.told = false;
    }

    /// A film's pictures and a voice's seconds come many times a second and change no records.
    pub fn light(&self, d: &Done) -> bool { matches!(d, Done::Drawn(..) | Done::Said(..) | Done::Recorded(..)) }

    pub fn said(&mut self, d: Done) {
        match d {
            Done::Drawn(turn, w, h, slot) => {
                self.drawing = false;
                if turn == self.view_turn { self.shown = Some((w, h, slot)); }
                if std::mem::take(&mut self.draw_again) { self.draw(); }
            }
            Done::Said(turn, tell) if self.player.as_ref().is_some_and(|p| p.0 == turn) => match tell {
                Tell::Plays { ms, length, paused } => { (self.audio.ms, self.audio.paused) = (ms, paused); if length > 0 { self.audio.length = length; } self.told = false; }
                Tell::Shown { w, h, slot } => self.shown = Some((w, h, slot)),
                Tell::Over | Tell::Failed => { self.stop_player(); self.told = false; }
                _ => {}
            },
            Done::Recorded(turn, tell) if self.recorder.as_ref().is_some_and(|p| p.0 == turn) => {
                match tell {
                    Tell::Listens { ms, level } => (self.audio.ms, self.audio.level) = (ms, level),
                    Tell::Kept { ms, bars } => {
                        self.recorder = None;
                        self.voice = Some((ms, bars));
                        self.audio = Audio { recorded: true, length: ms, ..Audio::default() };
                    }
                    _ => self.drop_voice(),
                }
                self.told = false;
            }
            _ => {}
        }
    }
}

impl App {
    /// A new message's file, or one that comes into view
    pub(super) fn load(&mut self, id: i64, kind: Kind, bytes: i64, muted: bool) {
        let all = match self.choice(LOAD) { 0 => true, 1 => self.wifi, _ => false };
        let Ok(Some(m)) = self.store.message(id) else { return };
        if m.once || m.file != File::NotHere as i64 { return; }
        if m.small && self.choice(LOAD) < 2 && !self.media.smaller(id).exists() { self.wish(Wish { id, asked: false, small: true }); }
        // Where there's a smaller picture, the large one waits until somebody looks at it.
        let wanted = matches!(kind, Kind::Voice | Kind::Gif) || (!m.small && matches!(kind, Kind::Photo | Kind::Sticker));
        if all && !muted && bytes <= BY_ITSELF && wanted { self.wish(Wish { id, asked: false, small: false }); }
    }
    pub(super) fn ask(&mut self, id: i64, asked: bool) { self.wish(Wish { id, asked, small: false }); }
    fn wish(&mut self, w: Wish) {
        let q = &mut self.media.queue;
        if self.media.coming.contains(&(w.id, w.small)) { return; }
        q.retain(|e| (e.id, e.small) != (w.id, w.small));
        // What the owner asks for comes before the rest.
        if w.asked { q.push_front(w); } else { q.push_back(w); }
    }

    pub(super) fn loads(&mut self) -> Db<()> {
        let mut later = VecDeque::new();
        while self.media.coming.len() < AT_ONCE && let Some(w) = self.media.queue.pop_front() {
            let Some(m) = self.store.message(w.id)?.filter(|m| m.kind.has_file() && (w.small || m.file != File::Here as i64)) else { continue };
            let net = Net::of(&m.key);
            if !self.account(net).ready() { if self.account(net).link == Link::In { later.push_back(w); } continue; }
            let room = free(&self.dir).saturating_sub(ROOM);
            if m.bytes as u64 > room && !w.small || room == 0 { if w.asked { self.out_of_room(); } continue; }
            self.media.coming.insert((w.id, w.small));
            if !w.small { self.store.file(w.id, File::Coming)?; }
            let most = if w.small { SMALLER } else if w.asked { LARGEST } else { BY_ITSELF as u64 }.min(room);
            let to = self.part(w.id, w.small);
            self.account(net).ask(Ask::Fetch { id: w.id, at: self.at(&m), source: m.source, small: w.small, to, most });
        }
        while let Some(w) = later.pop_back() { self.media.queue.push_front(w); }
        Ok(())
    }
    fn part(&self, id: i64, small: bool) -> PathBuf { self.media.file(id).with_extension(if small { "small" } else { "part" }) }

    /// A network has written the file, or can't.
    pub(super) fn loaded(&mut self, id: i64, small: bool, got: Got) -> Db<()> {
        let part = self.part(id, small);
        let m = self.store.message(id)?;
        // The message or the whole account can be gone by now.
        let Some(m) = m.filter(|_| self.media.coming.remove(&(id, small))) else { let _ = fs::remove_file(part); return Ok(()) };
        let got = if got == Got::All && fs::rename(&part, if small { self.media.smaller(id) } else { self.media.file(id) }).is_err() { Got::NoRoom } else { got };
        let _ = fs::remove_file(&part);
        if got == Got::NoRoom { self.full = true; }
        if small { if got == Got::All { self.small(id)?; if self.media.view.is_some_and(|v| v.0 == id) && m.file != File::Here as i64 { self.open_little(&m); } } return Ok(()); }
        self.store.file(id, match got { Got::All => File::Here, Got::Gone => File::Lost, _ => File::NotHere })?;
        for copy in self.store.copies(id)? {
            self.store.origin(copy, "")?;
            if got == Got::All && self.media.copy(id, copy) { self.store.file(copy, File::Here)?; self.account_mut(Net::of(&self.store.message(copy)?.map(|m| m.key).unwrap_or_default())).again = Instant::now(); } else { self.failed(copy)?; }
        }
        if got == Got::All {
            self.media.size += fs::metadata(self.media.file(id)).map_or(0, |m| m.len() as i64);
            if m.kind.seen() && !m.once { self.small(id)?; }
            if self.media.view.is_some_and(|v| v.0 == id) && !m.kind.moves() { self.open_picture(id)?; }
            if self.media.then_play == id { self.media.then_play = 0; self.play(id)?; }
        }
        self.status();
        Ok(())
    }

    pub(super) fn media_done(&mut self, done: Done) -> Db<()> {
        match done {
            Done::Small(id, shape) => {
                self.media.making.remove(&id);
                if let Some((w, h)) = shape {
                    if let Some(m) = self.store.message(id)? && (m.width, m.height) != (w, h) { self.store.shape(id, w, h)?; }
                    self.shell.say(&format!("small\n{id}"));
                }
            }
            Done::Opened(turn, picture) => if turn == self.media.view_turn && let Some((id, _)) = self.media.view {
                match picture {
                    Some(p) => { self.media.open = Some((id, true, p)); self.media.draw(); }
                    None => self.shell.say("shown\n0\n0\n0"),
                }
            },
            Done::Picked(turn, made) => if turn == self.media.pick_turn {
                self.shell.say(&format!("picked\n{}\n{}", made.is_some() as u8, matches!(made.as_deref(), Some(Picked::Film { .. })) as u8));
                self.media.picked = made;
                if self.media.view.is_some_and(|v| v.0 == PICKED) { self.open_picture(PICKED)?; }
            } else if matches!(made.as_deref(), Some(Picked::Film { .. })) { let _ = fs::remove_file(self.media.picked_file()); },
            light => self.media.said(light),
        }
        Ok(())
    }

    /// The small picture that stands in the chat
    fn small(&mut self, id: i64) -> Db<()> {
        let Some(m) = self.store.message(id)?.filter(|m| m.kind.seen() && !m.once) else { return Ok(()) };
        if !self.media.making.insert(id) { return Ok(()); }
        let here = m.file == File::Here as i64;
        let smaller = self.media.smaller(id);
        if !here && m.small && !smaller.exists() && self.choice(LOAD) < 2 { self.wish(Wish { id, asked: false, small: true }); }
        let whole = here.then(|| self.media.file(id));
        let (path, dir, notes, want, chip) = (self.media.small(id), self.dir.join("small"), self.notes.clone(), (m.width, m.height), self.media.chip);
        tokio::task::spawn_blocking(move || {
            let limits = (read::SMALL.0 as u16, read::SMALL.1 as u16);
            let open = |p: &Path| fs::read(p).ok().and_then(|data| picture::read(&data, Some(limits)));
            let sticker = m.kind == Kind::Sticker;
            let still = || {
                let film = whole.as_ref().filter(|_| m.kind.moves())?;
                let (w, h, _) = play::measure(film)?;
                let (w, h) = read::fit(w as i64, h as i64);
                write_small(&path, play::stills(film, w as usize, h as usize, 1, 0, chip).first()?).then_some((w, h))
            };
            let real = whole.as_deref().filter(|_| !m.kind.moves()).and_then(open).or_else(|| open(&smaller));
            let shape = real.map(|p| (p, true)).or_else(|| if m.kind.moves() && whole.is_some() { None } else { picture::preview(&m.preview).map(|p| (p, false)) }).and_then(|(p, real)| {
                // The message says how large the picture is, but only the picture knows.
                let (w, h) = if (real && !m.kind.moves()) || want.0 == 0 { picture::shape(&p, sticker) } else { want };
                write_small(&path, &p.small(w as usize, h as usize)).then_some((w, h))
            }).or_else(still).or_else(|| {
                let (p, (w, h)) = (picture::preview(&m.preview)?, want);
                (w > 0 && write_small(&path, &p.small(w as usize, h as usize))).then_some((w, h))
            });
            prune(&dir);
            let _ = notes.send(Note::Media(Done::Small(id, shape)));
        });
        Ok(())
    }

    /// Something to look at until the large one comes
    fn open_little(&mut self, m: &Message) {
        let data = fs::read(self.media.smaller(m.id)).ok().and_then(|d| picture::read(&d, None)).or_else(|| picture::preview(&m.preview));
        if let Some(p) = data { self.media.open = Some((m.id, false, Arc::new(p))); self.media.draw(); }
    }

    fn open_picture(&mut self, id: i64) -> Db<()> {
        let (notes, turn) = (self.notes.clone(), self.media.view_turn);
        // All that the largest zoom can show. A photo from a good camera has ten times as much.
        let most = Some((960, 1280));
        if id == PICKED {
            match self.media.picked.as_deref() {
                Some(Picked::Photo(p)) => {
                    let jpeg = p.jpeg.clone();
                    tokio::task::spawn_blocking(move || notes.send(Note::Media(Done::Opened(turn, picture::read(&jpeg, most).map(Arc::new)))));
                }
                // It plays at once, so that one sees what is sent.
                Some(Picked::Film { ms, .. }) => { let (ms, path) = (*ms, self.media.picked_file()); self.media.audio.length = ms; self.media.start_player(PICKED, path, 0, true); }
                None => {}
            }
            return Ok(());
        }
        let Some(m) = self.store.message(id)? else { return Ok(()) };
        if m.file != File::Here as i64 || m.kind.moves() {
            self.open_little(&m);
            if m.file != File::Here as i64 && m.file != File::Lost as i64 { self.ask(id, true); }
            return Ok(());
        }
        let path = self.media.file(id);
        tokio::task::spawn_blocking(move || notes.send(Note::Media(Done::Opened(turn, fs::read(path).ok().and_then(|d| picture::read(&d, most)).map(Arc::new)))));
        Ok(())
    }

    /// The one look at something is over when it's closed.
    pub(super) fn looked(&mut self) -> Db<()> {
        let Some((id, _)) = self.media.view.filter(|v| v.0 > 0) else { return Ok(()) };
        let Some(m) = self.store.message(id)?.filter(|m| m.once && m.file == File::Here as i64 && !m.sender.is_empty()) else { return Ok(()) };
        self.media.drop(id);
        self.store.seen_once(id)?;
        let visible = self.choice(RECEIPTS) != 0;
        self.todo(Job::Heard { target: self.at(&m), visible })
    }

    fn show(&mut self, id: i64, view: View) -> Db<()> {
        let same = self.media.view.is_some_and(|v| v.0 == id);
        if !same { self.looked()?; }
        if id == 0 || view.width == 0 || view.height == 0 || view.width * view.height > crate::screen::PIXELS { self.media.close(); return Ok(()); }
        if !same { self.media.close(); }
        self.media.view = Some((id, view));
        if let Some((_, p)) = self.media.player.as_ref().filter(|p| p.1.film && self.media.audio.message == id) { p.ask(Tune::View(Some(view))); return Ok(()); }
        if same && self.media.open.is_some() { self.media.draw(); } else { self.open_picture(id)?; }
        Ok(())
    }

    fn play(&mut self, id: i64) -> Db<()> {
        if self.media.audio.recording { return Ok(()); }
        if let Some((_, p)) = &self.media.player && self.media.audio.message == id { p.ask(Tune::Pause(!self.media.audio.paused)); return Ok(()); }
        self.media.stop_player();
        if id == 0 {
            if self.media.voice.is_some() { let path = self.media.voice_file(); self.media.start_player(0, path, 0, false); }
            return Ok(());
        }
        if id == PICKED { return self.open_picture(PICKED); }
        let Some(m) = self.store.message(id)?.filter(|m| matches!(m.kind, Kind::Voice | Kind::Sound | Kind::Video | Kind::Gif)) else { return Ok(()) };
        if m.file != File::Here as i64 { self.media.then_play = id; self.ask(id, true); return Ok(()); }
        let path = self.media.file(id);
        self.media.audio.length = m.seconds * 1000;
        self.media.start_player(id, path, 0, m.kind.moves());
        if m.kind == Kind::Voice && !m.sender.is_empty() && self.store.heard(id)? {
            let visible = self.choice(RECEIPTS) != 0;
            self.todo(Job::Heard { target: self.at(&m), visible })?;
        }
        Ok(())
    }

    /// A photo or film from the phone, which the shell opened for it
    fn pick(&mut self, file: Option<OwnedFd>) {
        self.media.drop_picked();
        let (notes, file, turn, to) = (self.notes.clone(), file.map(fs::File::from), self.media.pick_turn, self.media.picked_file());
        let room = free(&self.dir).saturating_sub(ROOM);
        tokio::task::spawn_blocking(move || {
            let look = || {
                let mut file = file?;
                let mut start = [0; 12];
                file.read_exact(&mut start).ok()?;
                file.rewind().ok()?;
                if &start[4..8] != b"ftyp" {
                    let mut data = vec![];
                    file.take(40 << 20).read_to_end(&mut data).ok()?;
                    return picture::to_send(&data).map(Picked::Photo);
                }
                if file.metadata().ok()?.len() > room { return None; }
                let bytes = std::io::copy(&mut file, &mut fs::File::create(&to).ok()?).ok()? as i64;
                let (w, h, ms) = play::measure(&to)?;
                Some(Picked::Film { w: w as i64, h: h as i64, ms, bytes })
            };
            let _ = notes.send(Note::Media(Done::Picked(turn, look().map(Box::new))));
        });
    }

    fn send_picked(&mut self, chat: i64, answers: i64, caption: &str) -> Db<()> {
        let Some(picked) = self.media.picked.take() else { return Ok(()) };
        self.media.stop_player();
        let text = read::words(caption.trim_start());
        match *picked {
            Picked::Photo(p) => {
                let size = (p.w as i64, p.h as i64);
                let n = New { kind: Kind::Photo, text, bytes: p.jpeg.len() as i64, size: read::fit(size.0, size.1), preview: p.preview, source: Made { size, bars: vec![] }.words(), ..New::default() };
                self.send_file(chat, answers, n, |path| fs::write(path, &p.jpeg).is_ok())
            }
            Picked::Film { w, h, ms, bytes } => {
                let n = New { kind: Kind::Video, text, bytes, seconds: (ms + 500) / 1000, size: read::fit(w, h), source: Made { size: (w, h), bars: vec![] }.words(), ..New::default() };
                let from = self.media.picked_file();
                self.send_file(chat, answers, n, |path| fs::rename(&from, path).is_ok())
            }
        }
    }

    fn send_voice(&mut self, chat: i64) -> Db<()> {
        let Some((ms, bars)) = self.media.voice.take() else { return Ok(()) };
        self.media.stop_player();
        let from = self.media.voice_file();
        let bytes = fs::metadata(&from).map_or(0, |m| m.len() as i64);
        let n = New { kind: Kind::Voice, seconds: ((ms + 500) / 1000).max(1), bytes, source: Made { size: (0, 1), bars }.words(), ..New::default() };
        let done = self.send_file(chat, 0, n, |path| fs::rename(&from, path).is_ok());
        self.media.drop_voice();
        done
    }

    fn send_file(&mut self, chat: i64, answers: i64, n: New, place: impl FnOnce(&Path) -> bool) -> Db<()> {
        let seen = n.kind.seen();
        let Some(id) = self.put(chat, n, answers)? else { return Ok(()) };
        let path = self.media.file(id);
        if !place(&path) { self.store.delete(id)?; self.out_of_room(); return Ok(()); }
        self.media.size += fs::metadata(&path).map_or(0, |m| m.len() as i64);
        self.store.file(id, File::Here)?;
        if seen { self.small(id)?; }
        Ok(())
    }

    pub(super) fn media_command(&mut self, word: &str, rest: &str, file: Option<OwnedFd>) -> Db<()> {
        let n = |i: usize| rest.split('\n').nth(i).and_then(|s| s.parse::<i64>().ok()).unwrap_or(0);
        let u = |i: usize| n(i).clamp(0, 4096) as usize;
        match word {
            "small" => self.small(n(0))?,
            "fetch" => self.ask(n(0), true),
            "show" => self.show(n(0), View { width: u(1), height: u(2), zoom: u(3).clamp(1, 8), x: u(4).min(100), y: u(5).min(100), turned: n(6) != 0 })?,
            "play" => self.play(n(0))?,
            "seek" => if let Some((_, p)) = &self.media.player { p.ask(Tune::From(n(0))); self.media.audio.ms = n(0).max(0); },
            "play-stop" => { self.media.then_play = 0; self.media.stop_player(); }
            "pick" => self.pick(file),
            "picked" => self.send_picked(n(0), n(1), rest.splitn(3, '\n').nth(2).unwrap_or(""))?,
            "voice" => self.send_voice(n(0))?,
            "record" => {
                self.media.stop_player();
                self.media.drop_voice();
                self.media.turn += 1;
                let (turn, notes) = (self.media.turn, self.notes.clone());
                self.media.recorder = Some((turn, Recorder::start(self.media.voice_file(), move |t| { let _ = notes.send(Note::Media(Done::Recorded(turn, t))); })));
                self.media.audio = Audio { recording: true, ..Audio::default() };
            }
            "record-stop" => if let Some((_, r)) = &self.media.recorder { r.stop(); },
            "record-drop" => { self.media.stop_player(); self.media.drop_voice(); }
            _ => log::warn!("The screens said {word:?}"),
        }
        Ok(())
    }
}
