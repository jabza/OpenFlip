//! A call, from the first word about it to its line in the chat. Its sound and its
//! pictures are in openflip-calls, which runs only as long as there is a call.
use super::{App, Db, Note, now, now_ms};
use crate::carry::{Order, Over, Part, Word};
use crate::net::{Ask, Called, Calling, Net};
use crate::shell::{self, receive, send, watch};
use crate::store::{Kind, New, State};
use std::io;
use std::os::fd::{AsRawFd, OwnedFd};
use std::sync::Arc;
use std::time::Duration;
use tokio::io::unix::AsyncFd;
use tokio::time::Instant;

const READ: Duration = Duration::from_secs(2); // How it ended stays on the screen for so long.
const OLD: i64 = 60;                           // Seconds after which nobody waits on the other side any more
const NEEDS_PERMISSION: i32 = 4;               // Of CallMessage.Hangup

// enum talk_call_state
#[derive(Clone, Copy, PartialEq, Debug)]
enum Stage { Comes, Calling, RingsThere, Rings, Joins, Talks, LostTouch, Over }
// enum talk_call_end is carry::Over

pub type Carrier = Box<dyn Fn() -> io::Result<(OwnedFd, Option<tokio::process::Child>)>>;

pub struct Call {
    turn: u64, line: Arc<AsyncFd<OwnedFd>>,
    chat: i64, key: String, id: u64,
    mine: bool, stage: Stage, end: Over, until: Option<Instant>,
    video: bool, camera: bool, muted: bool, speaker: bool, their_camera: bool, their_mute: bool,
    declined: bool,            // by the owner
    rings: bool,               // The owner hears it ring there.
    began: i64, since: i64,    // ms: on the clock, and on the one that nobody sets
    screens: [Option<OwnedFd>; 2],
}
impl Call {
    fn order(&self, order: &Order) {
        let words = serde_json::to_string(order).expect("plain words");
        if let Err(e) = send(self.line.as_raw_fd(), &words, None) { log::error!("The call doesn't listen: {e}"); }
    }
    fn runs(&self) -> bool { self.stage != Stage::Over }
}
impl Drop for Call {
    // That ends the process, and then what reads from it.
    fn drop(&mut self) { unsafe { libc::shutdown(self.line.as_raw_fd(), libc::SHUT_RDWR); } }
}

/// Starts the process that carries a call. Its standard input is the line to it.
pub fn carrier() -> io::Result<(OwnedFd, Option<tokio::process::Child>)> {
    let program = std::env::var_os("OPENFLIP_CALLS").map(std::path::PathBuf::from)
        .or_else(|| std::env::current_exe().ok().and_then(|p| Some(p.parent()?.join("openflip-calls"))).filter(|p| p.exists())).unwrap_or_else(|| "/usr/libexec/openflip-calls".into());
    let (ours, theirs) = shell::pair()?;
    let child = tokio::process::Command::new(program).stdin(theirs).stdout(std::process::Stdio::null()).kill_on_drop(true).spawn()?;
    Ok((ours, Some(child)))
}

fn steady_ms() -> i64 {
    let mut t = libc::timespec { tv_sec: 0, tv_nsec: 0 };
    unsafe { libc::clock_gettime(libc::CLOCK_MONOTONIC, &mut t); }
    t.tv_sec as i64 * 1000 + t.tv_nsec as i64 / 1_000_000
}

impl App {
    pub(super) fn calls(&self) -> bool { self.call.is_some() }
    pub(super) fn call_ends(&self) -> Option<Instant> { self.call.as_ref()?.until }

    fn begin_call(&mut self, chat: i64, key: &str, id: u64, mine: bool, video: bool) -> bool {
        self.turns += 1;
        let (turn, notes) = (self.turns, self.notes.clone());
        let started = (self.carrier)().and_then(|(fd, child)| Ok((Arc::new(watch(fd)?), child)));
        let (line, child) = match started { Ok(s) => s, Err(e) => { log::error!("No call: {e}"); return false } };
        let from = line.clone();
        tokio::spawn(async move {
            while let Some((words, file)) = receive(&from).await {
                match serde_json::from_str(&words) { Ok(w) => if notes.send(Note::Call(turn, Some((w, file)))).is_err() { break }, Err(e) => log::error!("The call said what isn't a word: {e}") }
            }
            let _ = notes.send(Note::Call(turn, None));
            // It gets a moment to let go of the microphone and the camera.
            if let Some(mut c) = child { let _ = tokio::time::timeout(Duration::from_secs(3), c.wait()).await; }
        });
        self.call = Some(Call { turn, line, chat, key: key.into(), id, mine, stage: if mine { Stage::Calling } else { Stage::Comes }, end: Over::HungUp, until: None, video, camera: false, muted: false,
            speaker: video, their_camera: false, their_mute: false, declined: false, rings: false, began: now_ms(), since: 0, screens: [None, None] });
        if Net::of(key) == Net::Signal { self.account(Net::Signal).ask(Ask::Call(Calling::Ways)); }
        true
    }

    pub(super) fn say_call(&mut self) {
        let Some(c) = &mut self.call else { return };
        if c.stage == Stage::Comes { return; }
        if c.rings != (c.stage == Stage::RingsThere) { c.rings = !c.rings; c.order(&Order::Rings(c.rings)); }
        let b = |on: bool| on as u8;
        self.shell.say(&format!("call\n{}\n{}\n{}\n{}\n{}\n{}\n{}\n{}\n{}\n{}\n{}", c.turn as u32, c.chat, c.stage as u8, c.end as u8, b(c.video), b(c.camera), b(c.muted), b(c.their_camera), b(c.their_mute), b(c.speaker), c.since));
    }
    /// For a shell that just came
    pub(super) fn show_call(&mut self) {
        self.say_call();
        let Some(c) = &self.call else { return };
        for (i, s) in c.screens.iter().enumerate() { if let Some(fd) = s { self.shell.give(&format!("screen\n{}", i + 1), Some(fd.as_raw_fd())); } }
    }

    // --- what the owner does ---

    pub(super) fn call_command(&mut self, word: &str, chat: i64, on: bool) -> Db<()> {
        if word == "dial" {
            if self.call.as_ref().is_some_and(Call::runs) { return Ok(()); }
            let Some(c) = self.store.about(chat)?.filter(|c| !c.group) else { return Ok(()) };
            let id = rand::random();
            self.media.stop_all();
            if self.begin_call(c.id, &c.key, id, true, on) {
                match c.net() {
                    Net::Signal => self.order(&Order::Dial { who: c.key, id, video: on }),
                    Net::Telegram => if !self.account(Net::Telegram).ask(Ask::Call(Calling::Ring { who: c.key, id, video: on })) { return self.call_over(Over::Failed); }
                }
            }
            self.say_call();
            return Ok(());
        }
        let Some(c) = &mut self.call else { return Ok(()) };
        if !c.runs() { return Ok(()); }
        match word {
            "pick-up" => if c.stage == Stage::Rings {
                c.stage = Stage::Joins;
                let (net, id) = (Net::of(&c.key), c.id);
                if net == Net::Signal { c.order(&Order::PickUp); } else { self.account(net).ask(Ask::Call(Calling::PickUp(id))); }
            }
            "hang-up" => {
                c.declined = c.stage == Stage::Rings;
                c.order(&Order::HangUp);
                self.call_over(Over::HungUp)?;
            }
            "call-mute" => { c.muted = on; c.order(&Order::Mute(on)); }
            "call-camera" => { c.camera = on; c.order(&Order::Camera(on)); }
            "call-speaker" => c.speaker = on,
            _ => {}
        }
        self.say_call();
        Ok(())
    }
    fn order(&self, order: &Order) { if let Some(c) = &self.call { c.order(order); } }

    // --- what the process says ---

    pub(super) fn call_said(&mut self, turn: u64, word: Option<(Word, Option<OwnedFd>)>) -> Db<()> {
        let Some(c) = self.call.as_mut().filter(|c| c.turn == turn) else { return Ok(()) };
        let Some((word, file)) = word else { return if c.runs() { log::error!("The call broke off"); self.call_over(Over::Failed) } else { Ok(()) } };
        match word {
            // Also after the end, since hanging up has to be told too
            Word::Tell { who, id, device, part } => {
                let net = Net::of(&who);
                if !self.account(net).ask(Ask::Call(Calling::Tell { who, id, device, part })) { self.order(&Order::Told { id, fine: false }); }
                return Ok(());
            }
            _ if !c.runs() => return Ok(()),
            Word::Signal(data) => { let id = c.id; self.account(Net::Telegram).ask(Ask::Call(Calling::Signal(id, data))); return Ok(()); }
            // Both called each other at once, and this one stays.
            Word::Rings { video } => { (c.mine, c.video, c.speaker, c.stage) = (false, video, video, Stage::Rings); self.media.stop_all(); }
            Word::RingsThere => if c.stage == Stage::Calling { c.stage = Stage::RingsThere; },
            Word::Talks => { c.stage = Stage::Talks; if c.since == 0 { c.since = steady_ms(); } }
            Word::LostTouch => if c.stage == Stage::Talks { c.stage = Stage::LostTouch; },
            Word::Over(why) => return self.call_over(why),
            Word::Camera(on) => c.their_camera = on,
            Word::Mute(on) => c.their_mute = on,
            Word::OwnCamera(on) => { if on || !c.camera { return Ok(()); } c.camera = false; c.order(&Order::Camera(false)); }
            Word::Shown { own, w, h, slot } => { self.shell.say(&format!("shown\n{w}\n{h}\n{slot}\n{}", own as u8 + 1)); return Ok(()); }
            Word::Screen { own } => {
                let Some(file) = file else { return Ok(()) };
                self.shell.give(&format!("screen\n{}", own as u8 + 1), Some(file.as_raw_fd()));
                c.screens[own as usize] = Some(file);
                return Ok(());
            }
        }
        self.say_call();
        Ok(())
    }

    /// It's over, and the chat says what became of it.
    pub(super) fn call_over(&mut self, why: Over) -> Db<()> {
        let Some(c) = self.call.as_mut().filter(|c| c.runs()) else { return Ok(()) };
        let seen = c.stage != Stage::Comes;
        (c.stage, c.end, c.camera, c.their_camera, c.until) = (Stage::Over, why, false, false, Some(Instant::now() + READ));
        let seconds = if c.since > 0 { ((steady_ms() - c.since) / 1000).max(1) } else { 0 };
        let (key, mine, declined) = (c.key.clone(), c.mine, c.declined);
        let n = New { wid: format!("call/{}", c.id), sender: if mine { String::new() } else { key.clone() }, order: c.began, at: c.began / 1000, kind: Kind::Call, video: c.video, seconds, heard: declined,
            state: if mine { State::Sent } else { State::Received }, ..New::default() };
        match Net::of(&key) {
            Net::Signal => self.wrote_call(&key, n, !mine && !declined && seconds == 0)?,
            // It writes that down by itself, but has to know.
            Net::Telegram => { let id = c.id; self.account(Net::Telegram).ask(Ask::Call(Calling::HangUp { id, seconds, lost: why == Over::Failed, busy: false })); }
        }
        if seen { self.say_call(); } else { self.call = None; }
        Ok(())
    }
    fn wrote_call(&mut self, key: &str, mut n: New, missed: bool) -> Db<()> {
        let chat = self.store.chat(key, false)?;
        n.counts = missed && !(self.visible && self.open == chat);
        if let Some(id) = self.store.add(chat, &n)? && missed { self.event(2, chat, id, Net::of(key)); }
        Ok(())
    }

    fn telegram_call(&self, id: u64) -> bool { self.call.as_ref().is_some_and(|c| c.id == id && c.runs() && Net::of(&c.key) == Net::Telegram) }
    fn call_gets_to(&mut self, id: u64, from: Stage, to: Stage) {
        if !self.telegram_call(id) { return; }
        if let Some(c) = self.call.as_mut().filter(|c| c.stage == from) { c.stage = to; self.say_call(); }
    }

    pub(super) fn call_tick(&mut self) {
        if !self.call_ends().is_some_and(|t| t <= Instant::now()) { return; }
        if let Some(c) = self.call.take() { self.shell.say(&format!("call\n{}\n{}\n0", c.turn as u32, c.chat)); }
    }

    // --- what the network says ---

    pub(super) fn called(&mut self, net: Net, said: Called) -> Db<()> {
        match said {
            Called::Ways(servers) => if let Some(c) = self.call.as_ref().filter(|c| Net::of(&c.key) == net) {
                // Somebody whom the owner never wrote to doesn't get to know where the phone is.
                let relayed = !self.store.spoke(c.chat)?;
                c.order(&Order::Ways { servers, relayed, little: !self.wifi });
            },
            Called::Told { id, fine } => self.order(&Order::Told { id, fine }),
            Called::Hear { who, id, device, part: Part::Offer { video, opaque }, theirs, mine, age } => {
                let missed = New { wid: format!("call/{id}"), sender: who.clone(), order: now_ms() - age as i64 * 1000, at: now() - age as i64, kind: Kind::Call, video, ..New::default() };
                let chat = self.chat(net, &who)?;
                let known = match chat { Some(c) => self.store.spoke(c)?, None => false };
                let busy = self.call.as_ref().is_some_and(|c| c.runs() && c.key != who);
                let answer = if age as i64 > OLD { None } else if !known { Some(Part::Hangup { kind: NEEDS_PERMISSION, device: 1 }) } else if busy { Some(Part::Busy) } else {
                    if !self.call.as_ref().is_some_and(Call::runs) && !self.begin_call(chat.unwrap_or(0), &who, id, false, video) { return self.wrote_call(&who, missed, true); }
                    // If both call each other, this process knows which call stays.
                    if let Some(c) = &mut self.call { c.id = id; }
                    self.order(&Order::Hear { who, id, device, part: Part::Offer { video, opaque }, theirs, mine, age });
                    return Ok(());
                };
                if let Some(part) = answer { self.account(net).ask(Ask::Call(Calling::Tell { who: who.clone(), id, device: None, part })); }
                self.wrote_call(&who, missed, true)?;
            }
            Called::Rings { who, id, video } => {
                let chat = self.store.chat(&who, false)?;
                let free = !self.call.as_ref().is_some_and(Call::runs);
                if !free || !self.begin_call(chat, &who, id, false, video) { self.account(net).ask(Ask::Call(Calling::HangUp { id, seconds: 0, lost: false, busy: true })); return Ok(()); }
                if let Some(c) = &mut self.call { c.stage = Stage::Rings; }
                self.media.stop_all();
                self.say_call();
            }
            Called::RingsThere(id) => self.call_gets_to(id, Stage::Calling, Stage::RingsThere),
            Called::Joins(id) => { self.call_gets_to(id, Stage::Calling, Stage::Joins); self.call_gets_to(id, Stage::RingsThere, Stage::Joins); }
            Called::Begin(id, agreed) => if self.telegram_call(id) { self.order(&Order::Begin { agreed: *agreed, little: !self.wifi }); },
            Called::Signal(id, data) => if self.telegram_call(id) { self.order(&Order::Signal(data)); },
            Called::Over(id, why) => if self.telegram_call(id) { return self.call_over(why); },
            Called::Hear { who, id, device, part, theirs, mine, age } => if self.call.as_ref().is_some_and(|c| c.key == who) { self.order(&Order::Hear { who, id, device, part, theirs, mine, age }); },
        }
        Ok(())
    }
}
