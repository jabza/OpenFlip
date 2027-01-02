// Pictures, sounds and films: loading and sending them, showing them and letting
// them be heard. The files stay in a folder that only this service can read. The
// screens get small pictures as plain pixels in files, and large ones in memory.
use super::*;
use crate::picture::{self, Picture, View};
use crate::play::{self, Ask, Player, Recorder, Tell};
use crate::screen::Screen;
use std::collections::VecDeque;
use std::fs;
use std::io::{Read, Write};
use std::os::fd::OwnedFd;
use wacore::download::{Downloadable, MediaType};
use waproto::protobuf::MessageField;
use whatsapp_rust::download::{ClientDownloadError, DownloadLimits};
use whatsapp_rust::features::{MediaReuploadRequest, MediaRetryResult};
use whatsapp_rust::{MessageId, MessageRef, UploadOptions};

pub enum Done {
    /// With the message as it is now, if the file moved
    Loaded(i64, Got, Option<Vec<u8>>),
    Small(i64, Option<(i64, i64)>),
    Opened(u64, Option<Arc<Picture>>),
    Drawn(u64, usize, usize, usize),
    Said(u64, Tell),
    Recorded(u64, Tell),
    Picked(Option<Box<picture::Made>>),
}
#[derive(Clone, Copy, PartialEq, Debug)]
pub enum Got { All, NoAnswer, Gone, NoRoom }

const AT_ONCE: usize = 2;
const BY_ITSELF: i64 = 3 << 20; // Larger ones wait for the owner
const LARGEST: u64 = 2 << 30;
const ROOM: u64 = 48 << 20;     // stays free on the phone
const SMALL_ONES: usize = 200;  // of up to 42 KB each
pub const PICKED: i64 = -1;     // A photo from the memory card that isn't sent yet

#[derive(Default)]
struct Audio { message: i64, paused: bool, recording: bool, recorded: bool, ms: i64, length: i64, level: u8 }

pub struct Media {
    dir: PathBuf, notes: mpsc::UnboundedSender<Note>,
    size: i64,
    queue: VecDeque<(i64, bool)>,      // And whether the owner asked for it
    coming: HashSet<i64>,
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
    picked: Option<Box<picture::Made>>,
    pub chip: fn(i32, i32) -> Option<Box<dyn play::Chip>>,
}

fn free(dir: &Path) -> u64 {
    let Ok(path) = std::ffi::CString::new(dir.as_os_str().as_encoded_bytes()) else { return 0 };
    let mut s: libc::statvfs = unsafe { std::mem::zeroed() };
    if unsafe { libc::statvfs(path.as_ptr(), &mut s) } < 0 { 0 } else { s.f_bavail as u64 * s.f_frsize as u64 }
}

/// The part of a message that a file belongs to
fn part(m: &wa::Message) -> Option<&dyn Downloadable> {
    if let Some(p) = m.image_message.as_option() { return Some(p); }
    if let Some(p) = m.video_message.as_option().or(m.ptv_message.as_option()) { return Some(p); }
    if let Some(p) = m.audio_message.as_option() { return Some(p); }
    if let Some(p) = m.document_message.as_option() { return Some(p); }
    if let Some(p) = m.sticker_message.as_option() { return Some(p); }
    None
}
/// Each kind of message has the same fields for its file, but shares no type for them.
macro_rules! each { ($m:expr, $p:ident => $what:block) => {
    if let Some($p) = $m.image_message.as_option_mut() $what
    else if let Some($p) = $m.video_message.as_option_mut() $what
    else if let Some($p) = $m.ptv_message.as_option_mut() $what
    else if let Some($p) = $m.audio_message.as_option_mut() $what
    else if let Some($p) = $m.document_message.as_option_mut() $what
    else if let Some($p) = $m.sticker_message.as_option_mut() $what
} }
/// A tiny picture that came inside the message
fn preview(m: &wa::Message) -> Option<Vec<u8>> {
    m.image_message.as_option().and_then(|p| p.jpeg_thumbnail.clone())
        .or_else(|| m.video_message.as_option().or(m.ptv_message.as_option()).and_then(|p| p.jpeg_thumbnail.clone()))
        .or_else(|| m.sticker_message.as_option().and_then(|p| p.png_thumbnail.clone())).filter(|p| !p.is_empty())
}

async fn load(client: &Client, path: &Path, m: &wa::Message, limit: u64) -> Got {
    let part_path = path.with_extension("part");
    let Ok(file) = fs::File::create(&part_path) else { return Got::NoRoom };
    let Some(part) = part(m) else { return Got::Gone };
    let got = match client.download_to_writer(part, file, DownloadLimits::new(limit + 1024, limit)).await {
        Ok(_) => if fs::rename(&part_path, path).is_ok() { Got::All } else { Got::NoRoom },
        Err(e) => {
            log::warn!("A file didn't come: {e}");
            let why = if let ClientDownloadError::WriterCleanup { failure, .. } = &e { failure } else { &e };
            match why {
                ClientDownloadError::ReferenceRejected(_) | ClientDownloadError::NoHostsAfterRefresh(_) | ClientDownloadError::Preparation(_) => Got::Gone,
                ClientDownloadError::WriterIo(_) => Got::NoRoom,
                _ => Got::NoAnswer,
            }
        }
    };
    let _ = fs::remove_file(part_path);
    got
}

/// WhatsApp forgets files after a few weeks. The phone that has them can send them once more.
async fn again(client: &Client, m: &wa::Message, at: &Ref) -> Option<wa::Message> {
    let key: [u8; 32] = part(m)?.media_key()?.try_into().ok()?;
    let (chat, sender) = (at.chat.parse::<Jid>().ok()?, at.sender.parse::<Jid>().ok());
    let target = MessageRef::new(&chat, MessageId::new(&at.id).ok()?, if at.mine { None } else { sender.as_ref() }, at.mine).ok()?;
    let request = MediaReuploadRequest { target, media_key: &key };
    match tokio::time::timeout(Duration::from_secs(60), client.media_reupload().request(&request)).await {
        Ok(Ok(MediaRetryResult::Success { direct_path, .. })) => { let mut m = m.clone(); each!(m, p => { p.direct_path = Some(direct_path); p.url = None; }); Some(m) }
        _ => None,
    }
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
                shown: None, picked: None, chip: play::venus }
    }
    pub fn file(&self, id: i64) -> PathBuf { self.dir.join("files").join(id.to_string()) }
    fn small(&self, id: i64) -> PathBuf { self.dir.join("small").join(id.to_string()) }
    fn voice_file(&self) -> PathBuf { self.dir.join("files").join("voice.part") }
    pub fn size(&self) -> i64 { self.size }
    pub fn busy(&self) -> bool { !self.coming.is_empty() || !self.queue.is_empty() }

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
        self.picked = None;
    }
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
        self.queue.retain(|q| q.0 != id);
        if let Ok(m) = fs::metadata(self.file(id)) && fs::remove_file(self.file(id)).is_ok() { self.size -= m.len() as i64; }
        let _ = fs::remove_file(self.small(id));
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
    pub fn wipe(&mut self) {
        self.stop_all();
        self.queue.clear();
        self.coming.clear();
        for d in ["files", "small"] { let d = self.dir.join(d); let _ = fs::remove_dir_all(&d); let _ = fs::create_dir_all(&d); }
        self.size = 0;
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
    pub(super) fn load(&mut self, id: i64, kind: Kind, bytes: i64, muted: i64) {
        let all = match self.choice(LOAD) { 0 => true, 1 => self.wifi, _ => false };
        if all && muted == 0 && bytes <= BY_ITSELF && matches!(kind, Kind::Photo | Kind::Sticker | Kind::Voice) { self.ask(id, false); }
    }
    fn ask(&mut self, id: i64, asked: bool) {
        let q = &mut self.media.queue;
        if self.media.coming.contains(&id) { return; }
        q.retain(|e| e.0 != id);
        // What the owner asks for comes before the rest.
        if asked { q.push_front((id, true)); } else { q.push_back((id, false)); }
    }

    pub(super) fn loads(&mut self) -> Db<()> {
        let Some(client) = self.client().cloned() else { return Ok(()) };
        while self.media.coming.len() < AT_ONCE && let Some((id, asked)) = self.media.queue.pop_front() {
            let Some(m) = self.store.message(id)?.filter(|m| m.kind.has_file() && m.file != File::Here as i64) else { continue };
            let Ok(message) = codec::message_decode(&m.proto) else { continue };
            let bytes = part(&message).and_then(|p| p.file_length()).unwrap_or(0);
            let room = free(&self.dir).saturating_sub(ROOM);
            if bytes > room || (!asked && bytes > BY_ITSELF as u64) { if asked { self.trouble = Trouble::NoRoom; self.status(); } continue; }
            self.media.coming.insert(id);
            self.store.file(id, File::Coming)?;
            let limit = if asked { LARGEST.min(room) } else { (BY_ITSELF as u64).min(room) };
            let (client, notes, path, at) = (client.clone(), self.notes.clone(), self.media.file(id), self.at(&m));
            tokio::spawn(async move {
                let (mut got, mut moved) = (load(&client, &path, &message, limit).await, None);
                if got == Got::Gone && let Some(m) = again(&client, &message, &at).await {
                    got = load(&client, &path, &m, limit).await;
                    moved = Some(codec::message_to_vec(&m));
                }
                let _ = notes.send(Note::Media(Done::Loaded(id, got, moved)));
            });
        }
        Ok(())
    }

    pub(super) fn media_done(&mut self, done: Done) -> Db<()> {
        match done {
            Done::Loaded(id, got, moved) => {
                // The message or the whole account can be gone by now.
                if !self.media.coming.remove(&id) { let _ = fs::remove_file(self.media.file(id)); return Ok(()); }
                let Some(m) = self.store.message(id)? else { let _ = fs::remove_file(self.media.file(id)); return Ok(()) };
                self.store.file(id, match got { Got::All => File::Here, Got::Gone => File::Lost, _ => File::NotHere })?;
                if got == Got::NoRoom { self.trouble = Trouble::NoRoom; }
                if got == Got::All {
                    self.media.size += fs::metadata(self.media.file(id)).map_or(0, |m| m.len() as i64);
                    if let Some(proto) = moved { self.store.proto(id, &proto)?; }
                    if matches!(m.kind, Kind::Photo | Kind::Sticker) { self.small(id)?; }
                    if self.media.view.is_some_and(|v| v.0 == id) && m.kind != Kind::Video { self.open_picture(id)?; }
                    if self.media.then_play == id { self.media.then_play = 0; self.play(id)?; }
                }
                self.status();
            }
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
            Done::Picked(made) => {
                self.shell.say(&format!("picked\n{}", made.is_some() as u8));
                self.media.picked = made;
                if self.media.view.is_some_and(|v| v.0 == PICKED) { self.open_picture(PICKED)?; }
            }
            light => self.media.said(light),
        }
        Ok(())
    }

    /// The small picture that stands in the chat
    fn small(&mut self, id: i64) -> Db<()> {
        let Some(m) = self.store.message(id)?.filter(|m| matches!(m.kind, Kind::Photo | Kind::Sticker | Kind::Video)) else { return Ok(()) };
        if !self.media.making.insert(id) { return Ok(()); }
        let whole = (m.file == File::Here as i64 && m.kind != Kind::Video).then(|| self.media.file(id));
        let (path, dir, notes, want) = (self.media.small(id), self.dir.join("small"), self.notes.clone(), (m.width, m.height));
        tokio::task::spawn_blocking(move || {
            let limits = (read::SMALL.0 as u16, read::SMALL.1 as u16);
            let open = |data: Vec<u8>| picture::read(&data, Some(limits));
            let inside = || codec::message_decode(&m.proto).ok().and_then(|m| preview(&m)).and_then(open);
            let shape = whole.as_ref().and_then(|p| fs::read(p).ok()).and_then(open).map(|p| (p, true)).or_else(|| inside().map(|p| (p, false))).and_then(|(p, real)| {
                // The message says how large the picture is, but only the picture knows.
                let (w, h) = if real || want.0 == 0 { picture::shape(&p, m.kind == Kind::Sticker) } else { want };
                write_small(&path, &p.small(w as usize, h as usize)).then_some((w, h))
            });
            prune(&dir);
            let _ = notes.send(Note::Media(Done::Small(id, shape)));
        });
        Ok(())
    }

    fn open_picture(&mut self, id: i64) -> Db<()> {
        let (notes, turn) = (self.notes.clone(), self.media.view_turn);
        // All that the largest zoom can show. A photo from a good camera has ten times as much.
        let most = Some((960, 1280));
        if id == PICKED {
            let Some(jpeg) = self.media.picked.as_ref().map(|p| p.jpeg.clone()) else { return Ok(()) };
            tokio::task::spawn_blocking(move || notes.send(Note::Media(Done::Opened(turn, picture::read(&jpeg, most).map(Arc::new)))));
            return Ok(());
        }
        let Some(m) = self.store.message(id)? else { return Ok(()) };
        let here = m.file == File::Here as i64 && m.kind != Kind::Video;
        if !here {
            // Something to look at until it comes
            if let Some(p) = codec::message_decode(&m.proto).ok().and_then(|m| preview(&m)).and_then(|p| picture::read(&p, None)) {
                self.media.open = Some((id, false, Arc::new(p)));
                self.media.draw();
            }
            self.ask(id, true);
            return Ok(());
        }
        let path = self.media.file(id);
        tokio::task::spawn_blocking(move || notes.send(Note::Media(Done::Opened(turn, fs::read(path).ok().and_then(|d| picture::read(&d, most)).map(Arc::new)))));
        Ok(())
    }

    fn show(&mut self, id: i64, view: View) -> Db<()> {
        if id == 0 || view.width == 0 || view.height == 0 || view.width * view.height > crate::screen::PIXELS { self.media.close(); return Ok(()); }
        let same = self.media.view.is_some_and(|v| v.0 == id);
        if !same { self.media.close(); }
        self.media.view = Some((id, view));
        if let Some((_, p)) = self.media.player.as_ref().filter(|p| p.1.film && self.media.audio.message == id) { p.ask(Ask::View(Some(view))); return Ok(()); }
        if same && self.media.open.is_some() { self.media.draw(); } else { self.open_picture(id)?; }
        Ok(())
    }

    fn play(&mut self, id: i64) -> Db<()> {
        if self.media.audio.recording { return Ok(()); }
        if let Some((_, p)) = &self.media.player && self.media.audio.message == id { p.ask(Ask::Pause(!self.media.audio.paused)); return Ok(()); }
        self.media.stop_player();
        if id == 0 {
            if self.media.voice.is_some() { let path = self.media.voice_file(); self.media.start_player(0, path, 0, false); }
            return Ok(());
        }
        let Some(m) = self.store.message(id)?.filter(|m| matches!(m.kind, Kind::Voice | Kind::Sound | Kind::Video)) else { return Ok(()) };
        if m.file != File::Here as i64 { self.media.then_play = id; self.ask(id, true); return Ok(()); }
        let path = self.media.file(id);
        self.media.audio.length = m.seconds * 1000;
        self.media.start_player(id, path, 0, m.kind == Kind::Video);
        if m.kind == Kind::Voice && !m.sender.is_empty() && self.store.heard(id)? {
            let visible = self.choice(RECEIPTS) != 0;
            self.todo(Job::Heard { target: self.at(&m), visible })?;
        }
        Ok(())
    }

    /// A photo from the memory card, which the shell opened for it
    pub(super) fn pick(&mut self, file: Option<OwnedFd>) {
        let (notes, file) = (self.notes.clone(), file.map(fs::File::from));
        self.media.picked = None;
        tokio::task::spawn_blocking(move || {
            let mut data = vec![];
            let whole = file.is_some_and(|f| f.take(40 << 20).read_to_end(&mut data).is_ok());
            let _ = notes.send(Note::Media(Done::Picked(if whole { picture::to_send(&data).map(Box::new) } else { None })));
        });
    }

    pub(super) fn photo(&mut self, chat: i64, caption: &str) -> Db<()> {
        let Some(made) = self.media.picked.take() else { return Ok(()) };
        let mut p = wa::message::ImageMessage::default();
        p.mimetype = Some("image/jpeg".into());
        (p.width, p.height, p.file_length) = (Some(made.w as u32), Some(made.h as u32), Some(made.jpeg.len() as u64));
        if !caption.trim().is_empty() { p.caption = Some(caption.trim().into()); }
        p.jpeg_thumbnail = Some(made.preview.clone());
        let mut m = wa::Message::default();
        m.image_message = MessageField::some(p);
        self.send_file(chat, m, |path| fs::write(path, &made.jpeg).is_ok())
    }

    pub(super) fn voice(&mut self, chat: i64) -> Db<()> {
        let Some((ms, bars)) = self.media.voice.take() else { return Ok(()) };
        self.media.stop_player();
        let from = self.media.voice_file();
        let mut a = wa::message::AudioMessage::default();
        a.mimetype = Some("audio/ogg; codecs=opus".into());
        (a.ptt, a.seconds, a.waveform) = (Some(true), Some(((ms + 500) / 1000).max(1) as u32), Some(bars));
        a.file_length = fs::metadata(&from).ok().map(|m| m.len());
        let mut m = wa::Message::default();
        m.audio_message = MessageField::some(a);
        let done = self.send_file(chat, m, |path| fs::rename(&from, path).is_ok());
        self.media.drop_voice();
        done
    }

    fn send_file(&mut self, chat: i64, m: wa::Message, place: impl FnOnce(&Path) -> bool) -> Db<()> {
        let Some(n) = read::read(&m) else { return Ok(()) };
        let kind = n.kind;
        let Some(id) = self.put(chat, n, 0)? else { return Ok(()) };
        let path = self.media.file(id);
        if !place(&path) { self.store.delete(id)?; self.trouble = Trouble::NoRoom; self.status(); return Ok(()); }
        self.media.size += fs::metadata(&path).map_or(0, |m| m.len() as i64);
        self.store.file(id, File::Here)?;
        if kind == Kind::Photo { self.small(id)?; }
        Ok(())
    }

    /// Whether WhatsApp has the file, so that the message can go
    pub(super) fn has_address(&self, m: &Message) -> bool {
        codec::message_decode(&m.proto).ok().is_some_and(|m| part(&m).is_some_and(|p| p.media_key().is_some_and(|k| k.len() == 32)))
    }

    pub(super) fn upload(&self, client: &Arc<Client>, m: &Message) {
        let (client, notes, path, id, proto) = (client.clone(), self.notes.clone(), self.media.file(m.id), m.id, m.proto.clone());
        tokio::spawn(async move {
            let send = async {
                let mut m = codec::message_decode(&proto).map_err(|e| e.to_string())?;
                let kind = part(&m).map(|p| p.app_info()).unwrap_or(MediaType::Document);
                let data = tokio::task::spawn_blocking(move || fs::read(path)).await.map_err(|e| e.to_string())?.map_err(|e| e.to_string())?;
                let up = client.upload(data, kind, UploadOptions::default()).await.map_err(|e| e.to_string())?;
                each!(m, p => {
                    (p.url, p.direct_path) = (Some(up.url), Some(up.direct_path));
                    (p.media_key, p.file_enc_sha256, p.file_sha256) = (Some(up.media_key.to_vec()), Some(up.file_enc_sha256.to_vec()), Some(up.file_sha256.to_vec()));
                    (p.file_length, p.media_key_timestamp) = (Some(up.file_length), Some(up.media_key_timestamp));
                });
                if let Some(a) = m.audio_message.as_option_mut() { a.streaming_sidecar = up.streaming_sidecar; }
                Ok(codec::message_to_vec(&m))
            };
            let _ = notes.send(Note::Uploaded(id, send.await));
        });
    }
    pub(super) fn uploaded(&mut self, id: i64, result: Result<Vec<u8>, String>) -> Db<()> {
        self.uploading.remove(&id);
        match result {
            Ok(proto) => { self.again = Instant::now(); self.store.proto(id, &proto) }
            Err(e) => { log::warn!("A file didn't go: {e}"); if self.online == Online::Online { self.failed(id) } else { Ok(()) } }
        }
    }

    pub(super) fn media_command(&mut self, word: &str, rest: &str) -> Db<()> {
        let n = |i: usize| rest.split('\n').nth(i).and_then(|s| s.parse::<i64>().ok()).unwrap_or(0);
        let u = |i: usize| n(i).clamp(0, 4096) as usize;
        match word {
            "small" => self.small(n(0))?,
            "fetch" => self.ask(n(0), true),
            "show" => self.show(n(0), View { width: u(1), height: u(2), zoom: u(3).clamp(1, 8), x: u(4).min(100), y: u(5).min(100), turned: n(6) != 0 })?,
            "play" => self.play(n(0))?,
            "seek" => if let Some((_, p)) = &self.media.player { p.ask(Ask::From(n(0))); self.media.audio.ms = n(0).max(0); },
            "play-stop" => { self.media.then_play = 0; self.media.stop_player(); }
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
            // The shell passes it on to whoever may write to the memory card.
            "keep" => if let Some(m) = self.store.message(n(0))?.filter(|m| m.file == File::Here as i64) && let Ok(file) = fs::File::open(self.media.file(m.id)) {
                self.shell.give(&format!("file\n{}\n{}", m.id, file_name(&m)), Some(std::os::fd::AsRawFd::as_raw_fd(&file)));
            },
            _ => log::warn!("The screens said {word:?}"),
        }
        Ok(())
    }
}

/// What a file is called on the memory card. A sender's own name for it can't lead out of the folder.
fn file_name(m: &Message) -> String {
    let clean: String = m.name.chars().map(|c| if c.is_control() || "/\\:*?\"<>|".contains(c) { '_' } else { c }).take(80).collect();
    let clean = clean.trim_start_matches('.').trim();
    if m.kind == Kind::File && !clean.is_empty() { return clean.into(); }
    let sort = codec::message_decode(&m.proto).ok().and_then(|m| {
        [m.image_message.as_option().and_then(|p| p.mimetype.clone()), m.video_message.as_option().and_then(|p| p.mimetype.clone()),
         m.audio_message.as_option().and_then(|p| p.mimetype.clone()), m.document_message.as_option().and_then(|p| p.mimetype.clone()),
         m.sticker_message.as_option().and_then(|p| p.mimetype.clone())].into_iter().flatten().next()
    }).unwrap_or_default();
    let end = match sort.split(';').next().unwrap_or("").trim() {
        "image/jpeg" => "jpg", "image/png" => "png", "image/webp" => "webp", "video/mp4" => "mp4", "video/3gpp" => "3gp", "audio/ogg" => "ogg", "audio/mpeg" => "mp3",
        "audio/mp4" | "audio/aac" | "audio/x-m4a" => "m4a", "application/pdf" => "pdf", _ => match m.kind { Kind::Photo => "jpg", Kind::Video => "mp4", Kind::Voice | Kind::Sound => "ogg", _ => "bin" },
    };
    format!("WhatsApp {} {}.{end}", m.at, m.id)
}
