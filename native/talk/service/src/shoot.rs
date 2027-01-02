//! What the camera sees, for a photo or a film to send. The view goes to the screen
//! while the camera is open, and the film is made of the same pictures.
use crate::camera::{Camera, LARGE, VIEW};
use crate::app::media::{Picked, ROOM, free};
use crate::mp4::{Maker, RATE};
use crate::picture;
use crate::screen::Screen;
use crate::sound::Card;
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{Receiver, Sender, TryRecvError, channel};
use std::time::{Duration, Instant};

const SOUND: i32 = 64000;                         // Bits in a second
const LONGEST: Duration = Duration::from_secs(600);
const SETTLES: usize = 4;                         // Pictures until the light is right

pub enum Ask {
    /// The screen has room for so many lines.
    Cut(usize),
    Snap, Film, Done,
}
pub enum Tell {
    /// It sees something. The film began so many milliseconds ago.
    Sees { films: Option<i64> },
    Shown { h: usize, slot: usize },
    Failed,
    /// A photo or a film is being made, and this is what became of it. Nothing more comes.
    Made(Option<Box<Picked>>),
}

/// Lets go of the camera when it's dropped, and of a film that isn't done.
pub struct Finder { ask: Sender<Ask> }
impl Finder {
    pub fn start(screen: Arc<Screen>, path: PathBuf, tell: impl Fn(Tell) + Send + 'static) -> Finder {
        let (ask, asked) = channel();
        std::thread::Builder::new().name("camera".into()).spawn(move || look(&screen, &path, &tell, &asked)).ok();
        Finder { ask }
    }
    pub fn ask(&self, what: Ask) { let _ = self.ask.send(what); }
}

/// The microphone has a thread of its own. Without one, a film has no sound.
struct Ear { stop: Arc<AtomicBool>, heard: Receiver<Vec<i16>> }
impl Ear {
    fn open() -> Ear {
        let (to, heard) = channel();
        let stop = Arc::new(AtomicBool::new(false));
        let told = stop.clone();
        std::thread::Builder::new().name("microphone".into()).spawn(move || {
            let Some(mut card) = Card::listen() else { return };
            let mut piece = [0i16; RATE as usize / 50];
            while !told.load(Ordering::Relaxed) && card.read(&mut piece) && to.send(piece.to_vec()).is_ok() {}
        }).ok();
        Ear { stop, heard }
    }
}
impl Drop for Ear { fn drop(&mut self) { self.stop.store(true, Ordering::Relaxed); } }

fn look(screen: &Screen, path: &Path, tell: &impl Fn(Tell), asked: &Receiver<Ask>) {
    let Some(mut camera) = Camera::open(false) else { tell(Tell::Failed); return };
    let mut film: Option<(Maker, Ear, Instant)> = None;
    let mut first = vec![]; // Picture of the film
    let (mut height, mut said) = (VIEW.1, false);
    loop {
        let mut over = false;
        match asked.try_recv() {
            Ok(Ask::Cut(h)) => height = h.clamp(2, VIEW.1),
            Ok(Ask::Snap) => { drop(camera); tell(Tell::Made(photo())); return; }
            Ok(Ask::Film) if film.is_none() => match Maker::new(path, Some(VIEW), SOUND) {
                Some(m) => { film = Some((m, Ear::open(), Instant::now())); said = false; }
                None => { tell(Tell::Made(None)); return; }
            },
            Ok(Ask::Done) => over = film.is_some(),
            Err(TryRecvError::Disconnected) => return,
            _ => {}
        }
        let Some(view) = camera.view() else { if film.is_none() { tell(Tell::Failed); return; } drop(camera); tell(Tell::Made(film.and_then(|(m, ..)| made(m, path, &first)))); return };
        if let Some((m, ear, since)) = &mut film {
            if first.is_empty() { first = view.to_vec(); }
            let fine = m.picture(view, since.elapsed().as_millis() as u32) && ear.heard.try_iter().all(|p| m.sound(&p));
            over |= !fine || since.elapsed() > LONGEST || path.parent().is_none_or(|d| free(d) < ROOM);
        }
        if over { drop(camera); tell(Tell::Made(film.and_then(|(m, ..)| made(m, path, &first)))); return; }
        let slot = screen.next();
        let from = (VIEW.1 - height) / 2 * VIEW.0;
        screen.slot(slot)[..VIEW.0 * height].copy_from_slice(&view[from..from + VIEW.0 * height]);
        if !std::mem::replace(&mut said, true) { tell(Tell::Sees { films: film.as_ref().map(|f| f.2.elapsed().as_millis() as i64) }); }
        tell(Tell::Shown { h: height, slot });
    }
}

fn photo() -> Option<Box<Picked>> {
    let mut camera = Camera::open(true)?;
    for _ in 1..SETTLES { camera.large()?; }
    let rgb = camera.large()?;
    picture::from_camera(rgb, LARGE.0, LARGE.1).map(|p| Box::new(Picked::Photo(p)))
}
fn made(m: Maker, path: &Path, first: &[u16]) -> Option<Box<Picked>> {
    let ms = m.end()?;
    let bytes = std::fs::metadata(path).ok()?.len() as i64;
    Some(Box::new(Picked::Film { w: VIEW.0 as i64, h: VIEW.1 as i64, ms, bytes, preview: picture::of_film(first, VIEW.0, VIEW.1) }))
}
