//! What Signal and Telegram have in common, as far as the records and the screens
//! care. Each network runs beside the rest: it gets an Ask and answers with a Said.
//!
//! People and chats have keys: "s:" and an address of Signal's, "g:" and the master
//! key of a Signal group, "t:" and a number of Telegram's. The owner's own is "".
use crate::carry::{Agreed, Bytes, Over, Part, Server};
use crate::store::{Kind, New, Quote, State};
use serde::{Deserialize, Serialize};
use std::path::PathBuf;
use tokio::sync::{mpsc, oneshot};

#[derive(Clone, Copy, PartialEq, Eq, Debug, Hash)]
pub enum Net { Signal, Telegram }
pub const NETS: [Net; 2] = [Net::Signal, Net::Telegram];
impl Net {
    pub fn of(key: &str) -> Net { if key.starts_with("t:") { Net::Telegram } else { Net::Signal } }
    pub fn group(key: &str) -> bool { key.starts_with("g:") || key.starts_with("t:-") }
    pub fn from(n: i64) -> Option<Net> { NETS.get(usize::try_from(n).ok()?).copied() }
}

// As in talk.h
#[derive(Clone, Copy, PartialEq, Debug, Default)] pub enum Link { #[default] Out = 1, Joining, In }
#[derive(Clone, Copy, PartialEq, PartialOrd, Debug, Default)] pub enum Online { #[default] Offline, Connecting, Online }
#[derive(Clone, Copy, PartialEq, Debug, Default)] pub enum Trouble { #[default] Fine, Ended, Banned, Outdated, Wrong, TooOften, NoCode, NoNetwork, NotBuilt }
#[derive(Clone, Copy, PartialEq, Debug, Default)] pub enum Step { #[default] Busy, Human, Code, LockPin, Password, Email, FirstName }
#[derive(Clone, Copy, PartialEq, Debug, Default)] pub enum Way { #[default] None, Text, Call, App, Email }
impl Step {
    pub fn from(n: i64) -> Step { use Step::*; [Busy, Human, Code, LockPin, Password, Email, FirstName].get(n as usize).copied().unwrap_or_default() }
}

/// What the owner has to do next to join, if anything
#[derive(Clone, PartialEq, Debug, Default)]
pub struct Joining { pub step: Step, pub trouble: Trouble, pub way: Way, pub other: Way, pub digits: i64, pub wait: u64, pub hint: String }

/// A message in the records, as its network finds it again. Place orders a chat.
#[derive(Clone, Debug, PartialEq, Default, Serialize, Deserialize)]
pub struct Ref { pub chat: String, pub wid: String, pub sender: String, pub at: i64 }

/// What a network has to be told. Each is kept in the records until it was, so
/// nothing that was done without a connection is lost.
#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub enum Job {
    /// Visible to those who wrote them, or not
    Read { chat: String, list: Vec<(String, String)>, visible: bool },
    /// A voice note, or what is for one look
    Heard { target: Ref, visible: bool },
    Mark { chat: String, what: Mark, on: bool },
    React { target: Ref, emoji: String, was: String },
    TakeBack(Ref),
    Hide(Ref),
    /// Signal knows the new words by a name of their own.
    Edit { target: Ref, text: String, kind: i64, wid: String },
    Clear(String),
    Leave(String),
    Vanish { chat: String, seconds: i64 },
    Vote { target: Ref, options: Vec<i64> },
    Name { chat: String, name: String },
    Add { chat: String, number: String },
    Remove { chat: String, who: String },
}
#[derive(Clone, Copy, Debug, PartialEq, Serialize, Deserialize)]
pub enum Mark { Archive, Pin, Mute, Unread, Block }
impl Job {
    pub fn chat(&self) -> &str {
        match self {
            Job::Read { chat, .. } | Job::Mark { chat, .. } | Job::Clear(chat) | Job::Leave(chat) | Job::Vanish { chat, .. } | Job::Name { chat, .. } | Job::Add { chat, .. } | Job::Remove { chat, .. } => chat,
            Job::Heard { target, .. } | Job::React { target, .. } | Job::TakeBack(target) | Job::Hide(target) | Job::Edit { target, .. } | Job::Vote { target, .. } => &target.chat,
        }
    }
}

/// A message on its way out
#[derive(Clone, Debug, Default)]
pub struct Out {
    pub id: i64, pub chat: String, pub wid: String, pub at: i64, pub kind: Kind, pub text: String,
    pub name: String, pub seconds: i64, pub place: (f64, f64), pub quote: Option<Quote>, pub vanish: i64,
    pub file: PathBuf, pub here: bool, pub size: (i64, i64), pub bars: Vec<u8>, pub preview: Vec<u8>,
    pub forwarded: Option<Ref>,    // from the same network, which can pass it on by itself
    pub source: Vec<u8>,           // of that one
}

pub enum Ask {
    Join(String),
    Answer(Step, String),
    OtherWay,
    /// Forgets what was begun, or the account
    Leave,
    Online { on: bool, wifi: bool },
    /// The phone was asleep, so what was open is dead by now.
    Look,
    /// The owner looks at the chats, or not any more.
    Here(bool),
    Open(String), Close(String), Older { chat: String, before: i64 },
    Writes(String),
    Send(Box<Out>),
    /// Whether one that the network took is still on its way, after everything began anew
    Check { chat: String, wid: String },
    Do(i64, Job),
    Fetch { id: i64, at: Ref, source: Vec<u8>, small: bool, to: PathBuf, most: u64 },
    Find(String),
    About(String),
    Group { name: String, numbers: Vec<String> },
    /// Words, or none for what is popular. The number comes back with the answer.
    Films(u64, String),
    Film { what: Want, file: i64, to: PathBuf },
    Call(Calling),
    /// The phone goes off.
    Quit,
}

/// Parts of a chat that changed. What is None stays.
#[derive(Clone, Default, Debug, PartialEq)]
pub struct Facts {
    pub key: String, pub group: bool, pub listed: bool, pub at: i64,
    pub name: Option<String>, pub about: Option<String>, pub safety: Option<String>,
    pub archived: Option<bool>, pub pinned: Option<i64>, pub muted: Option<i64>, pub unread: Option<i64>, pub mentioned: Option<bool>,
    pub closed: Option<bool>, pub admin: Option<bool>, pub may_add: Option<bool>, pub may_name: Option<bool>, pub callable: Option<bool>,
    pub vanish: Option<i64>, pub blocked: Option<bool>, pub members: Option<Vec<(String, bool)>>, pub count: Option<i64>,
}

#[derive(Clone, Copy, PartialEq, Debug)]
pub enum Got { All, NoAnswer, Gone, NoRoom }

/// A short film without sound, in the list to choose from
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Film { pub size: (i64, i64), pub seconds: i64, pub bytes: i64, pub small: i64, pub file: i64 }
/// One to look at, or for a message
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Want { Look { turn: u64, n: usize }, Send(i64) }

/// Where a chat isn't named, Signal doesn't say it. The records know it by the message.
pub enum Said {
    Joining(Joining),
    In { key: String, name: String, number: String },
    Out(Trouble),
    Online(Online),
    Trouble(Trouble),
    /// Whether it waits for the owner to solve its puzzle, and sends nothing until then
    Asks(bool),
    /// All that was missed is there.
    CaughtUp,
    Loading(i64),
    Person { key: String, name: String, number: String, also: String },
    Chat(Box<Facts>),
    Gone(String),
    /// Old ones come from before and make no sound.
    Message { chat: String, new: Box<New>, old: bool },
    /// Answered once the records have all that was said before, so that the network may forget it
    Kept(oneshot::Sender<bool>),
    /// A piece of a chat's past. Nothing is missing between its ends.
    Page { chat: String, list: Vec<New>, newest: bool, before: i64, start: bool },
    /// The words that a message answers, which come a little later than itself
    Quoted { chat: String, wid: String, quote: Quote },
    Sent { chat: String, was: String, wid: String, order: i64, at: i64, source: Vec<u8> },
    NotSent { chat: String, wid: String, again: bool },
    /// The network has it now and keeps it until it's sent.
    Took { id: i64, wid: String },
    Did(i64, bool),
    /// Other words for one that its author names by any of its versions
    Edit { chat: String, wid: String, by: String, text: String, new: String },
    /// The same message as it is now
    Changed { chat: String, new: Box<New> },
    TookBack { chat: String, wids: Vec<String>, by: Option<String> },
    Erased { chat: String, wids: Vec<String> },
    React { chat: String, wid: String, author: Option<String>, who: String, emoji: String, at: i64 },
    /// All of them, by sign: how many, and whether the owner is one
    Reactions { chat: String, wid: String, list: Vec<(String, i64, bool)> },
    Receipt { chat: String, wids: Vec<String>, who: String, state: State },
    ReadUntil { chat: String, order: i64 },
    HeardIt { chat: String, wid: String },
    Writes { chat: String, who: String, on: bool },
    Vote { chat: String, wid: String, author: String, who: String, options: i64, at: i64 },
    Votes { chat: String, wid: String, list: Vec<(i64, bool)> },
    Vanish { chat: String, seconds: i64 },
    Loaded { id: i64, small: bool, got: Got },
    Found(Result<Option<String>, ()>),
    Films(u64, Option<Vec<Film>>),
    FilmHere(Want, bool),
    Call(Called),
    Stopped,
}

// --- calls ---

/// What a call needs from its network
#[derive(Clone, Debug)]
pub enum Calling {
    /// The servers that two phones use to find each other
    Ways,
    Tell { who: String, id: u64, device: Option<u32>, part: Part },
    /// Telegram's library sets up its calls by itself. It only has to know what the owner wants.
    Ring { who: String, id: u64, video: bool },
    PickUp(u64),
    /// Lost: nobody hung up. Busy: the owner didn't see this one.
    HangUp { id: u64, seconds: i64, lost: bool, busy: bool },
    /// For the other side's engine
    Signal(u64, Bytes),
}

/// What a network has for a call
#[derive(Clone, Debug)]
pub enum Called {
    Ways(Vec<Server>),
    Told { id: u64, fine: bool },
    /// Age is in seconds, and the keys are those of the two accounts.
    Hear { who: String, id: u64, device: u32, part: Part, theirs: Bytes, mine: Bytes, age: u64 },
    /// From here on Telegram's. Somebody calls.
    Rings { who: String, id: u64, video: bool },
    RingsThere(u64),
    /// Both want to talk,
    Joins(u64),
    /// and this is how.
    Begin(u64, Box<Agreed>),
    /// From the other side's engine
    Signal(u64, Bytes),
    Over(u64, Over),
}

/// Tells the rest what happened in a network.
#[derive(Clone)]
pub struct Voice { net: Net, turn: u64, notes: mpsc::UnboundedSender<crate::app::Note> }
impl Voice {
    pub fn new(net: Net, turn: u64, notes: mpsc::UnboundedSender<crate::app::Note>) -> Voice { Voice { net, turn, notes } }
    pub fn say(&self, said: Said) { let _ = self.notes.send(crate::app::Note::Said(self.net, self.turn, said)); }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn jobs_survive_the_records() {
        let target = Ref { chat: "g:01ab".into(), wid: "1700000000123".into(), sender: "s:x".into(), at: 1700000000 };
        for job in [
            Job::Read { chat: "g:01ab".into(), list: vec![("s:x".into(), "1".into())], visible: true },
            Job::Mark { chat: "t:5".into(), what: Mark::Archive, on: true },
            Job::React { target: target.clone(), emoji: "👍".into(), was: String::new() },
            Job::Edit { target, text: "two\nlines".into(), kind: 0, wid: "2".into() },
            Job::Leave("t:-100".into()),
        ] {
            let words = serde_json::to_string(&job).unwrap();
            assert_eq!(serde_json::from_str::<Job>(&words).unwrap(), job);
        }
        assert_eq!((Net::of("t:5"), Net::of("g:01"), Net::of("s:x")), (Net::Telegram, Net::Signal, Net::Signal));
    }
}
