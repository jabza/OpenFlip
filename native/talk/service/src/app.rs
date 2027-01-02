// Everything meets here: what the networks say, what the screens ask for, and the
// records between them. One thing happens after the other, and whatever takes
// long runs beside it and reports back with a Note.
#[path = "media.rs"]
pub mod media;
#[path = "call.rs"]
pub mod call;
use crate::net::{self, Ask, Facts, Job, Joining, Link, Mark, Net, NETS, Online, Ref, Said, Step, Trouble, Voice};
use crate::number;
use crate::pace::{self, Pace, clock};
use crate::read;
use crate::shell::{Heard, Shell};
use crate::store::{Chat, Field, File, Kind, Message, New, Quote, State, Store};
use media::Media;
use std::collections::{HashMap, HashSet};
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::time::Duration;
use tokio::sync::{mpsc, oneshot};
use tokio::time::Instant;

pub enum Note {
    /// The number tells an old connection from the present one.
    Said(Net, u64, Said),
    Media(media::Done),
    /// The same for a call. Nothing means that its process ended.
    Call(u64, Option<(crate::carry::Word, Option<std::os::fd::OwnedFd>)>),
    /// The phone goes off, or the service gets a new version.
    Quit,
}

/// Begins to talk to a network. Its folder is for its own keys.
pub type Starter = Box<dyn Fn(Net, PathBuf, Voice) -> mpsc::UnboundedSender<Ask>>;

// enum talk_choice, and whether there's an account, for each network
pub const STAY: i64 = 0;
pub const RECEIPTS: i64 = 1;
pub const LOAD: i64 = 2;
pub const GROUPS: i64 = 3;
const SIGNED_IN: i64 = 100;
pub const DEFAULTS: [i64; 4] = [pace::ALWAYS, 1, 1, 1];

const TYPING: Duration = Duration::from_secs(15);
const TRIES: i64 = 4;
const ASKED: Duration = Duration::from_secs(3600); // The puzzle may no longer be needed then.
const READ_AT_ONCE: usize = 100;
/// ms between two signs of life. Signal's server ends a connection after 90 quiet seconds.
/// Telegram's library says after how many, see telegram/tdlib.patch.
const BEAT: [i64; 2] = if cfg!(test) { [5_300, 9_000] } else { [85_000, 240_000] };
const ANSWERS: Duration = Duration::from_millis(1500); // After that the phone stays awake for it,
const GIVES_UP: Duration = Duration::from_secs(45);    // and for no longer than this.

// enum talk_search
#[derive(Clone, Copy, PartialEq)] enum Search { Found = 2, NotThere, NoAnswer }

struct Account {
    line: Option<mpsc::UnboundedSender<Ask>>, turn: u64,
    stopping: bool,            // The old one is still about to end
    next: Option<String>,      // The number to join with after that
    link: Link, online: Online, trouble: Trouble,
    joining: Joining, until: Instant,
    loading: i64,
    key: String, name: String, number: String,
    paused: bool, caught_up: bool,
    beat: i64,                 // when the connection last was alive, by pace::clock()
    asked: Option<Instant>,    // whether it still is
    sending: HashSet<i64>,
    doing: Option<i64>,
    again: Instant, misses: u32, // when to go on with what waits, and how often that went wrong
    asks: bool,                // for a puzzle to be solved
}
impl Account {
    fn new(signed_in: bool) -> Account {
        let now = Instant::now();
        Account { line: None, turn: 0, stopping: false, next: None, link: if signed_in { Link::In } else { Link::Out }, online: Online::Offline, trouble: Trouble::Fine,
                  joining: Joining::default(), until: now, loading: -1, key: String::new(), name: String::new(), number: String::new(), paused: false, caught_up: false, beat: 0, asked: None,
                  sending: HashSet::new(), doing: None, again: now, misses: 0, asks: false }
    }
    /// Something didn't get through. It's tried again soon, and then ever less often.
    fn later(&mut self) {
        let wait = if self.asks { ASKED } else { Duration::from_secs(5 << self.misses.min(6)) };
        self.again = Instant::now() + wait;
        self.misses += 1;
    }
    fn now(&mut self) { (self.again, self.misses) = (Instant::now(), 0); }
    fn ask(&self, ask: Ask) -> bool { self.line.as_ref().is_some_and(|l| l.send(ask).is_ok()) }
    fn ready(&self) -> bool { self.link == Link::In && self.online == Online::Online && self.line.is_some() && !self.stopping }
}

/// A search for somebody, in each network that has an account
#[derive(Default)]
struct Find { asked: [bool; 2], chat: [i64; 2], silent: bool }

pub struct App {
    dir: PathBuf,
    store: Store,
    shell: Shell,
    notes: mpsc::UnboundedSender<Note>,
    start: Starter,
    accounts: [Account; 2],
    full: bool,                // The phone's storage
    open: i64,                 // The chat in front
    visible: bool,             // The tool is on the screen
    lit: bool,                 // So is the screen
    wifi: bool,
    typing: HashMap<i64, (String, Instant)>,
    told: Option<Instant>,     // that the owner writes
    find: Option<Find>,
    pace: Pace,
    rest: Option<(bool, Option<i64>)>, // What the shell knows of it
    seen: i64,
    ends: Option<i64>,         // When the next message disappears
    last: i64,                 // The newest name for a message of the owner's
    emptied: bool,
    call: Option<call::Call>, turns: u64, events: Vec<String>,
    pub carrier: call::Carrier,
    pub media: Media,
}

fn since() -> Duration { std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap_or_default() }
pub fn now() -> i64 { since().as_secs() as i64 }
pub fn now_ms() -> i64 { since().as_millis() as i64 }

type Db<T> = rusqlite::Result<T>;
type Answers = Vec<oneshot::Sender<bool>>;

impl App {
    pub fn new(dir: &Path, shell: Shell, notes: mpsc::UnboundedSender<Note>, start: Starter) -> Db<App> {
        let store = Store::open(&dir.join("chats.db"))?;
        let account = |net: Net| store.choice(SIGNED_IN + net as i64).map(|c| Account::new(c == Some(1)));
        let accounts = [account(Net::Signal)?, account(Net::Telegram)?];
        let media = Media::new(dir, notes.clone());
        Ok(App {
            dir: dir.into(), store, shell, notes, start, accounts, full: false, open: 0, visible: false, lit: false, wifi: true, typing: HashMap::new(), told: None,
            find: None, pace: Pace::new(clock()), rest: None, seen: 0, ends: None, last: 0, emptied: false, call: None, turns: 0, events: vec![], carrier: Box::new(call::carrier), media,
        })
    }

    pub async fn run(mut self, mut notes: mpsc::UnboundedReceiver<Note>) {
        for net in NETS { if self.account(net).link == Link::In { self.begin(net); } }
        self.ends = self.store.next_end().ok().flatten();
        loop {
            let wait = self.next_look();
            tokio::select! {
                biased;
                heard = self.shell.next() => match heard {
                    Heard::Came => self.hello(),
                    Heard::Went => { self.visible = false; self.leave_chat(); self.media.stop_all(); self.here(); }
                    Heard::Said(words, file) => self.batch(|a| a.command(&words, file)),
                },
                Some(note) = notes.recv() => {
                    if matches!(note, Note::Quit) { return self.quit(notes).await; }
                    let note = match note { Note::Media(d) if self.media.light(&d) => { self.media.said(d); self.media.tick(&mut self.shell); self.line(Instant::now()); continue } n => n };
                    let (mut answers, mut next, mut quits) = (vec![], Some(note), false);
                    let ok = self.store.begin().is_ok();
                    // All that is there already, in one go. A few hundred chats come at once after joining.
                    for more in (0..200).rev() {
                        match next { Some(Note::Quit) => { quits = true; break } Some(n) => self.note(n, &mut answers), None => break }
                        next = if more > 0 { notes.try_recv().ok() } else { None };
                    }
                    let ok = ok && self.store.commit().is_ok();
                    if !ok { self.store.give_up(); self.out_of_room(); }
                    for answer in answers { let _ = answer.send(ok); }
                    self.changed();
                    if quits { return self.quit(notes).await; }
                }
                _ = tokio::time::sleep_until(wait) => {}
            }
            self.keep_up();
            if !self.shell.here() && !self.full && self.accounts.iter().all(|a| a.link == Link::Out && a.line.is_none() && !a.stopping) { return; }
        }
    }

    fn account(&self, net: Net) -> &Account { &self.accounts[net as usize] }
    fn account_mut(&mut self, net: Net) -> &mut Account { &mut self.accounts[net as usize] }

    fn batch(&mut self, work: impl FnOnce(&mut App) -> Db<()>) {
        let done = self.store.begin().and_then(|_| work(self)).and_then(|_| self.store.commit());
        if let Err(e) = done { log::error!("{e}"); self.store.give_up(); }
        self.changed();
    }
    /// The screens are about to look at something that was just made.
    fn now_or_never(&mut self) -> Db<()> { self.store.commit()?; self.store.begin() }

    /// Something that wants a sound or a notice. The screens look it up, so it's only said once the records have it.
    fn event(&mut self, what: u8, chat: i64, id: i64, net: Net) { self.events.push(format!("event\n{what}\n{chat}\n{id}\n{}", net as u8)); }

    /// The screens look at the records again.
    fn changed(&mut self) {
        for e in std::mem::take(&mut self.events) { self.shell.say(&e); }
        // What was deleted would stay in the file, readable for whoever gets hold of the phone.
        if std::mem::take(&mut self.emptied) && let Err(e) = self.store.vacuum() { log::error!("{e}"); }
        let now = self.store.changes();
        if now != self.seen { self.seen = now; self.ends = self.store.next_end().ok().flatten(); self.shell.say("changed"); }
    }

    fn hello(&mut self) {
        for net in NETS { self.say_account(net); }
        self.status();
        self.media.say_audio(&mut self.shell);
        self.show_call();
        self.rest = None;
        for (chat, (who, _)) in &self.typing { self.shell.say(&format!("typing\n{chat}\n{who}")); }
        self.shell.say("changed");
    }

    fn status(&mut self) { let size = self.media.size(); self.shell.say(&format!("status\n{}\n{size}", self.full as u8)); }
    fn out_of_room(&mut self) { self.full = true; self.status(); }

    fn say_account(&mut self, net: Net) {
        let a = self.account(net);
        let j = &a.joining;
        let wait = a.until.saturating_duration_since(Instant::now()).as_secs_f32().ceil();
        let online = if a.paused { Online::Offline } else { a.online };
        let line = |s: &str| s.replace(['\n', '\r'], " ");
        let said = format!("account\n{}\n{}\n{}\n{}\n{}\n{}\n{}\n{}\n{wait}\n{}\n{}\n{}\n{}", net as u8, a.link as u8, online as u8, a.trouble as u8, j.step as u8, j.way as u8, j.other as u8,
            j.digits, a.loading, line(&j.hint), line(&a.name), a.number);
        self.shell.say(&said);
    }

    // --- the accounts ---

    fn begin(&mut self, net: Net) {
        let Some(dir) = self.folder(net) else { self.account_mut(net).trouble = Trouble::NotBuilt; return self.out_of_room() };
        let turn = self.account(net).turn + 1;
        let line = (self.start)(net, dir, Voice::new(net, turn, self.notes.clone()));
        let a = self.account_mut(net);
        (a.line, a.turn, a.paused, a.caught_up, a.online) = (Some(line), turn, false, false, Online::Connecting);
        self.ask_online(net, true);
        if self.visible { self.account(net).ask(Ask::Here(true)); }
        self.pace.look(clock());
        self.say_account(net);
    }
    fn folder(&self, net: Net) -> Option<PathBuf> {
        use std::os::unix::fs::DirBuilderExt;
        let dir = self.dir.join(match net { Net::Signal => "signal", Net::Telegram => "telegram" });
        std::fs::DirBuilder::new().recursive(true).mode(0o700).create(&dir).map_err(|e| log::error!("{e}")).ok().map(|_| dir)
    }
    fn ask_online(&self, net: Net, on: bool) { self.account(net).ask(Ask::Online { on, wifi: self.wifi }); }

    fn join(&mut self, net: Net, number: &str) {
        let a = self.account_mut(net);
        if a.link == Link::In { return; }
        (a.link, a.trouble, a.joining, a.number) = (Link::Joining, Trouble::Fine, Joining::default(), number.into());
        // One that was begun with another number has to be gone first.
        if a.line.is_some() { self.end(net); }
        let a = self.account_mut(net);
        if a.stopping { a.next = Some(number.into()); } else { self.begin(net); self.account(net).ask(Ask::Join(number.into())); }
        self.say_account(net);
    }

    /// Takes this phone out of the account, or forgets that it was joining.
    fn end(&mut self, net: Net) {
        let a = self.account_mut(net);
        a.stopping = a.ask(Ask::Leave);
        (a.line, a.online, a.doing, a.next, a.loading) = (None, Online::Offline, None, None, -1);
        a.sending.clear();
    }

    /// The account is gone from this phone, so its chats go too.
    fn wipe(&mut self, net: Net, trouble: Trouble) -> Db<()> {
        self.end(net);
        for id in self.store.wipe(net)? { self.media.drop(id); }
        self.emptied = true;
        let turn = self.account(net).turn;
        let stopping = self.account(net).stopping;
        *self.account_mut(net) = Account { turn, stopping, trouble, ..Account::new(false) };
        let gone: Vec<i64> = self.typing.keys().copied().filter(|c| !matches!(self.store.about(*c), Ok(Some(_)))).collect();
        for chat in gone { self.typing_over(chat); }
        if self.open != 0 && self.store.about(self.open)?.is_none() { self.open = 0; }
        self.say_account(net);
        self.status();
        Ok(())
    }

    /// Each network says goodbye, and what came by then is written down.
    async fn quit(mut self, mut notes: mpsc::UnboundedReceiver<Note>) {
        self.media.stop_all();
        // The other side hears of it while there is still a line.
        if self.calls() {
            self.batch(|a| a.call_command("hang-up", 0, false));
            let end = Instant::now() + Duration::from_millis(500);
            while let Ok(Some(note)) = tokio::time::timeout_at(end, notes.recv()).await { let mut a = vec![]; self.batch(|s| { s.note(note, &mut a); Ok(()) }); for a in a { let _ = a.send(true); } }
            self.call = None;
        }
        for a in &mut self.accounts { a.stopping |= a.ask(Ask::Quit); }
        let end = Instant::now() + Duration::from_secs(8);
        while self.accounts.iter().any(|a| a.stopping) && let Ok(Some(note)) = tokio::time::timeout_at(end, notes.recv()).await {
            let mut answers = vec![];
            let ok = self.store.begin().is_ok();
            self.note(note, &mut answers);
            let ok = self.store.commit().is_ok() && ok;
            for answer in answers { let _ = answer.send(ok); }
        }
    }

    pub fn choice(&self, n: i64) -> i64 { self.store.choice(n).ok().flatten().unwrap_or(DEFAULTS.get(n as usize).copied().unwrap_or(0)) }

    // --- what the networks say ---

    fn note(&mut self, note: Note, answers: &mut Answers) {
        let done = match note {
            Note::Said(net, turn, said) => {
                let old = self.account(net).turn != turn || self.account(net).line.is_none();
                match said {
                    Said::Stopped => { self.stopped(net, turn); Ok(()) }
                    // From before the account was left
                    _ if old => Ok(()),
                    Said::Message { chat, new, old } => self.message(net, &chat, *new, old),
                    Said::Kept(done) => { answers.push(done); Ok(()) }
                    said => self.said(net, said),
                }
            }
            Note::Media(done) => self.media_done(done),
            Note::Call(turn, word) => self.call_said(turn, word),
            Note::Quit => Ok(()),
        };
        if let Err(e) = done { log::error!("{e}"); }
    }

    fn stopped(&mut self, net: Net, turn: u64) {
        if self.account(net).turn != turn { return; }
        let a = self.account_mut(net);
        let by_itself = !a.stopping && a.line.is_some();
        (a.stopping, a.line, a.online, a.doing) = (false, None, Online::Offline, None);
        a.sending.clear();
        if let Some(number) = a.next.take() { self.begin(net); self.account(net).ask(Ask::Join(number)); }
        // It fell over. It gets another chance a little later.
        else if by_itself { a.again = Instant::now() + Duration::from_secs(30); if a.link == Link::Joining { (a.link, a.trouble) = (Link::Out, Trouble::NoNetwork); } }
        self.say_account(net);
    }

    fn chat(&self, net: Net, key: &str) -> Db<Option<i64>> { if key.is_empty() || Net::of(key) != net { Ok(None) } else { self.store.find(key) } }
    /// A message by its chat, or only by its author and name
    fn target(&self, net: Net, chat: &str, wid: &str, author: Option<&str>) -> Db<Option<Message>> {
        let chat = match self.chat(net, chat)? { Some(c) => Some(c), None if chat.is_empty() => self.store.whose(net, wid, author.unwrap_or(""))?, None => None };
        let Some(chat) = chat else { return Ok(None) };
        match self.store.by_wid(chat, wid, author)? { Some(id) => self.store.message(id), None => Ok(None) }
    }

    fn said(&mut self, net: Net, said: Said) -> Db<()> {
        match said {
            Said::Joining(j) => {
                let a = self.account_mut(net);
                if a.link == Link::In { return Ok(()); }
                (a.link, a.trouble, a.until) = (Link::Joining, j.trouble, Instant::now() + Duration::from_secs(j.wait));
                a.joining = j;
                self.say_account(net);
            }
            Said::In { key, name, number } => {
                let new = self.account(net).link != Link::In;
                let a = self.account_mut(net);
                (a.link, a.key, a.joining) = (Link::In, key, Joining::default());
                if new { a.trouble = Trouble::Fine; }
                if !name.is_empty() { a.name = name; }
                if !number.is_empty() { a.number = number; }
                if new { self.store.choose(SIGNED_IN + net as i64, 1)?; }
                self.say_account(net);
            }
            Said::Out(trouble) => {
                let was = self.account(net).link;
                self.wipe(net, trouble)?;
                if was == Link::In { self.event(3, 0, 0, net); }
            }
            Said::Online(online) => {
                let a = self.account_mut(net);
                if a.online == online { return Ok(()); }
                (a.online, a.asked, a.beat) = (online, None, clock());
                if online == Online::Online { a.trouble = Trouble::Fine; a.now(); } else { a.caught_up = false; }
                self.say_account(net);
            }
            Said::There => (self.account_mut(net).asked, self.account_mut(net).beat) = (None, clock()),
            Said::Trouble(t) => { self.account_mut(net).trouble = t; self.say_account(net); }
            Said::Asks(asks) => {
                let a = self.account_mut(net);
                if a.link != Link::In { return Ok(()); }
                let new = asks && !a.asks;
                (a.asks, a.joining.step) = (asks, if asks { Step::Human } else { Step::Busy });
                if asks { a.later(); } else { a.trouble = Trouble::Fine; a.now(); }
                self.say_account(net);
                if new { self.event(4, 0, 0, net); }
            }
            Said::CaughtUp => {
                self.account_mut(net).caught_up = true;
                if self.accounts.iter().all(|a| a.link != Link::In || a.caught_up) { self.pace.caught_up(clock()); }
            }
            Said::Loading(percent) => if self.account(net).loading != percent { self.account_mut(net).loading = percent; self.say_account(net); },
            Said::Person { key, name, number, also } => { self.store.learn(&also, &key)?; self.store.person(&key, &name, &number)?; }
            Said::Chat(facts) => { self.facts(*facts)?; }
            Said::Gone(key) => self.store.gone(&key)?,
            Said::Quoted { chat, wid, quote } => if let Some(m) = self.target(net, &chat, &wid, None)? { self.store.quoted(m.id, &quote)?; },
            Said::Page { chat, list, newest, before, start } => if let Some(id) = self.chat(net, &chat)? {
                for gone in self.store.page(id, &list, newest, before, start)? { self.media.drop(gone); }
                if self.open == id { self.come(id)?; }
            },
            Said::Sent { chat, was, wid, order, at, source } => if let Some(m) = self.target(net, &chat, &was, Some(""))? {
                let a = self.account_mut(net);
                a.sending.remove(&m.id);
                a.misses = 0;
                self.store.sent(m.id, &wid, order, at, &source)?;
            },
            Said::NotSent { chat, wid, again } => if let Some(m) = self.target(net, &chat, &wid, Some(""))? {
                let a = self.account_mut(net);
                a.sending.remove(&m.id);
                a.later();
                if !again { self.failed(m.id)?; }
            },
            Said::Took { id, wid } => self.store.called(id, &wid)?,
            Said::Did(id, done) => self.did(net, id, done)?,
            Said::Edit { chat, wid, by, text, new } => if let Some(m) = self.target(net, &chat, &wid, Some(&by))? {
                self.store.edit(m.id, &text, true)?;
                self.store.version(m.id, &new)?;
            },
            Said::Changed { chat, new } => if let Some(id) = self.chat(net, &chat)? { self.store.renew(id, &new)?; },
            Said::TookBack { chat, wids, by } => for wid in wids {
                let Some(m) = self.target(net, &chat, &wid, by.as_deref())? else { continue };
                self.media.drop(m.id);
                self.store.take_back(m.id)?;
            },
            Said::Erased { chat, wids } => for wid in wids {
                let Some(m) = self.target(net, &chat, &wid, None)? else { continue };
                self.media.drop(m.id);
                self.store.delete(m.id)?;
            },
            Said::React { chat, wid, author, who, emoji, at } => if let Some(m) = self.target(net, &chat, &wid, author.as_deref())? { self.store.react(m.id, &who, &emoji, at)?; },
            Said::Reactions { chat, wid, list } => if let Some(m) = self.target(net, &chat, &wid, None)? { self.store.reactions(m.id, &list)?; },
            Said::Receipt { chat, wids, who, state } => for wid in wids {
                let Some(m) = self.target(net, &chat, &wid, Some(""))? else { continue };
                self.store.receipt(m.chat, &wid, &who, state)?;
            },
            Said::ReadUntil { chat, order } => if let Some(id) = self.chat(net, &chat)? { self.store.read_until(id, order)?; },
            Said::HeardIt { chat, wid } => if let Some(m) = self.target(net, &chat, &wid, Some(""))? { self.store.heard(m.id)?; },
            Said::Writes { chat, who, on } => if let Some(id) = self.chat(net, &chat)? {
                if !on { self.typing_over(id); return Ok(()); }
                let who = self.store.same(&who)?;
                self.shell.say(&format!("typing\n{id}\n{who}"));
                self.typing.insert(id, (who, Instant::now() + TYPING));
            },
            Said::Vote { chat, wid, author, who, options, at } => if let Some(m) = self.target(net, &chat, &wid, Some(&author))? { self.store.vote(m.id, &who, options, at)?; },
            Said::Loaded { id, small, got } => self.loaded(id, small, got)?,
            Said::Found(found) => self.found(net, found)?,
            Said::Films(turn, list) => self.films(turn, list),
            Said::FilmHere(what, here) => self.film_here(what, here)?,
            Said::Call(c) => self.called(net, c)?,
            Said::Message { .. } | Said::Kept(_) | Said::Stopped => {}
        }
        Ok(())
    }

    fn facts(&mut self, f: Facts) -> Db<i64> {
        let id = self.store.facts(&f)?;
        if f.members.is_some() && self.open == id { self.seen = 0; }
        Ok(id)
    }

    fn message(&mut self, net: Net, key: &str, mut n: New, old: bool) -> Db<()> {
        let chat = self.store.chat(key, Net::group(key))?;
        let c = self.store.about(chat)?.unwrap_or_default();
        let theirs = !n.sender.is_empty();
        // Telegram does this by itself.
        if net == Net::Signal && theirs && n.kind != Kind::News && self.blocked(&c, &n.sender)? { return Ok(()); }
        let front = self.visible && self.open == chat;
        let quiet = old || matches!(n.kind, Kind::News);
        let mention = n.mentions && c.group;
        // Telegram counts them too, and says so beside.
        n.counts = theirs && !front && !quiet && net == Net::Signal;
        n.mentions = mention && !front && !quiet;
        let (sender, wid, kind, bytes, seconds) = (n.sender.clone(), n.wid.clone(), n.kind, n.bytes, n.seconds);
        let Some(id) = self.store.add(chat, &n)? else { return if net == Net::Signal { Ok(()) } else { self.store.renew(chat, &n) } };
        if quiet { return Ok(()); }
        self.typing_over(chat);
        if net == Net::Signal {
            if !theirs { self.store.read(chat)?; } // Written on another device, so the rest was read there
            if c.archived && theirs && !self.muted(&c) { self.store.set(chat, Field::Archived, 0)?; }
        }
        if theirs && front { self.say_read(&c, vec![(sender, wid)])?; }
        if theirs { self.announce(&c, id, kind, seconds, mention, front); }
        self.load(id, kind, bytes, self.muted(&c));
        Ok(())
    }

    fn blocked(&self, c: &Chat, who: &str) -> Db<bool> {
        if c.blocked || !c.group { return Ok(c.blocked); }
        Ok(match self.store.find(who)? { Some(id) => self.store.about(id)?.is_some_and(|c| c.blocked), None => false })
    }
    fn muted(&self, c: &Chat) -> bool { c.muted < 0 || c.muted > now() }

    /// A sound and a notice, if the owner wants one. The screens know how.
    fn announce(&mut self, c: &Chat, id: i64, kind: Kind, seconds: i64, mention: bool, front: bool) {
        if kind == Kind::Call { if seconds == 0 { self.event(2, c.id, id, c.net()); } return; }
        if front || c.archived && self.muted(c) || self.muted(c) && !mention || c.group && !mention && self.choice(GROUPS) == 0 { return; }
        self.event(0, c.id, id, c.net());
        if !c.group || mention { self.pace.talks(clock()); }
    }

    fn typing_over(&mut self, chat: i64) { if self.typing.remove(&chat).is_some() { self.shell.say(&format!("typing\n{chat}\n")); } }

    // --- what the screens ask for ---

    fn command(&mut self, words: &str, file: Option<std::os::fd::OwnedFd>) -> Db<()> {
        let (word, rest) = words.split_once('\n').unwrap_or((words, ""));
        let n = |i: usize| rest.split('\n').nth(i).and_then(|s| s.parse::<i64>().ok()).unwrap_or(0);
        let s = |i: usize| rest.split('\n').nth(i).unwrap_or("");
        let tail = |i: usize| rest.splitn(i + 1, '\n').nth(i).unwrap_or("").to_string();
        let net = || Net::from(n(0)).unwrap_or(Net::Signal);
        match word {
            "look" => self.look_now(),
            "visible" => {
                let wifi = n(1) != 0;
                let (moved, lights) = (self.wifi != wifi, n(2) != 0 && !self.lit);
                (self.visible, self.wifi, self.lit) = (n(0) != 0, wifi, n(2) != 0);
                if moved { for net in NETS { if !self.account(net).paused { self.ask_online(net, true); } } }
                if lights { self.beat(20_000); } // Nobody should have to wait until it notices.
                if !self.visible { self.leave_chat(); } else { self.status(); }
                self.media.visible(self.visible);
                self.here();
            }
            "join" => match number::whole(s(1), n(2) as u16) {
                Some(number) => self.join(net(), &format!("+{number}")),
                None => if self.account(net()).link != Link::In { self.account_mut(net()).trouble = Trouble::Wrong; self.say_account(net()); },
            },
            "answer" => if self.account(net()).link == Link::Joining || self.account(net()).asks {
                let a = self.account_mut(net());
                (a.joining.step, a.trouble) = (Step::Busy, Trouble::Fine);
                a.ask(Ask::Answer(Step::from(n(1)), tail(2)));
                self.say_account(net());
            },
            "other-way" => if self.account(net()).link == Link::Joining { self.account_mut(net()).trouble = Trouble::Fine; self.account(net()).ask(Ask::OtherWay); self.say_account(net()); },
            "join-stop" => if self.account(net()).link == Link::Joining { self.wipe(net(), Trouble::Fine)?; },
            "sign-out" => self.wipe(net(), Trouble::Fine)?,
            "open" => self.front(n(0))?,
            "older" => if let Some(c) = self.store.about(n(0))? && let Some(m) = self.store.lowest(c.id)? { self.account(c.net()).ask(Ask::Older { chat: c.key, before: m.wid.parse().unwrap_or(0) }); },
            "dial" | "pick-up" | "hang-up" | "call-mute" | "call-speaker" | "call-camera" => self.call_command(word, n(0), if word == "dial" { n(1) } else { n(0) } != 0)?,
            "typing" => if let Some(c) = self.store.about(n(0))? && !self.told.is_some_and(|t| t.elapsed() < Duration::from_secs(5)) && (c.group || c.net() == Net::Telegram || self.store.spoke(c.id)?) {
                self.told = Some(Instant::now());
                self.account(c.net()).ask(Ask::Writes(c.key));
            },
            "draft" => self.store.draft(n(0), &tail(1))?,
            "mark" => self.mark(n(0), s(1), n(2) != 0)?,
            "clear" => if let Some(c) = self.store.about(n(0))? {
                for id in self.store.clear(c.id)? { self.media.drop(id); }
                self.todo(Job::Clear(c.key))?;
            },
            "leave" => if let Some(c) = self.store.about(n(0))?.filter(|c| c.group) { self.todo(Job::Leave(c.key))?; },
            "vanish" => if let Some(c) = self.store.about(n(0))? { self.store.set(c.id, Field::Vanish, n(1))?; self.todo(Job::Vanish { chat: c.key, seconds: n(1) })?; },
            "find" => self.search(s(0), n(1) as u16)?,
            "group" => self.group(net(), n(1) as u16, s(2), &tail(3))?,
            "group-name" => if let Some(c) = self.store.about(n(0))?.filter(|c| c.group) { self.todo(Job::Name { chat: c.key, name: s(1).into() })?; },
            "group-add" => if let Some(c) = self.store.about(n(0))?.filter(|c| c.group) && let Some(number) = number::whole(s(2), n(1) as u16) { self.todo(Job::Add { chat: c.key, number: format!("+{number}") })?; },
            "group-remove" => if let Some(c) = self.store.about(n(0))?.filter(|c| c.group) && let Some(who) = self.store.member(c.id, n(1))? { self.todo(Job::Remove { chat: c.key, who })?; },
            "info" => if let Some(c) = self.store.about(n(0))? { self.account(c.net()).ask(Ask::About(c.key)); },
            "send" => self.write(n(0), n(1), &tail(2))?,
            "place" => if let (Ok(a), Ok(b)) = (s(1).parse(), s(2).parse()) { self.put(n(0), New { kind: Kind::Place, place: (a, b), ..New::default() }, 0)?; },
            "person" => { self.put(n(0), New { kind: Kind::Person, text: tail(2).replace(['\n', '\r'], " "), name: number::plain(s(1)), ..New::default() }, 0)?; }
            "retry" => if let Some(m) = self.store.message(n(0))? && self.store.state(m.id, State::Sending)? {
                // Under a new name, since the network may know the old one.
                let wid = self.new_wid(Net::of(&m.key));
                self.store.called(m.id, &wid)?;
                self.account_mut(Net::of(&m.key)).now();
            },
            "edit" => if let Some(m) = self.store.message(n(0))?.filter(|m| m.sender.is_empty()) {
                let net = Net::of(&m.key);
                let wid = if net == Net::Signal { self.new_wid(net) } else { String::new() };
                self.store.edit(m.id, &tail(1), true)?;
                self.store.version(m.id, &wid)?;
                self.todo(Job::Edit { target: self.at(&m), text: tail(1), kind: m.kind as i64, wid })?;
            },
            "delete" => if let Some(m) = self.store.message(n(0))? {
                self.media.drop(m.id);
                let never_left = matches!(m.state, State::Sending | State::Failed);
                if n(1) != 0 && !never_left { self.store.take_back(m.id)?; self.todo(Job::TakeBack(self.at(&m)))?; }
                else { self.store.delete(m.id)?; self.todo(Job::Hide(self.at(&m)))?; }
            },
            "react" => if let Some(m) = self.store.message(n(0))? {
                let was = self.store.react(m.id, "", s(1), now())?;
                self.todo(Job::React { target: self.at(&m), emoji: s(1).into(), was })?;
            },
            "star" => self.store.star(n(0), n(1) != 0)?,
            "forward" => self.forward(n(0), n(1))?,
            "vote" => if let Some(m) = self.store.message(n(0))? {
                self.store.vote(m.id, "", n(1), now_ms())?;
                self.todo(Job::Vote { target: self.at(&m), options: (0..12).filter(|i| n(1) >> i & 1 != 0).collect() })?;
            },
            "choose" => { self.store.choose(n(0), n(1))?; for a in &mut self.accounts { a.now(); } }
            "tidy" => { let unsent = self.store.unsent()?; self.media.tidy(&unsent); self.store.files_gone()?; self.full = false; self.status(); }
            _ => self.media_command(word, rest, file)?,
        }
        Ok(())
    }

    fn at(&self, m: &Message) -> Ref { Ref { chat: m.key.clone(), wid: m.wid.clone(), sender: m.sender.clone(), at: m.at } }
    fn todo(&mut self, job: Job) -> Db<()> {
        let net = Net::of(job.chat());
        self.account_mut(net).now();
        match serde_json::to_string(&job) { Ok(words) => self.store.todo(net, &words), Err(e) => { log::error!("{e}"); Ok(()) } }
    }

    fn here(&self) { for a in &self.accounts { a.ask(Ask::Here(self.visible)); } }
    fn leave_chat(&mut self) {
        let was = std::mem::take(&mut self.open);
        self.media.drop_gifs();
        if was != 0 && let Ok(Some(c)) = self.store.about(was) { self.account(c.net()).ask(Ask::Close(c.key)); }
    }

    fn front(&mut self, chat: i64) -> Db<()> {
        if self.open != chat { self.leave_chat(); }
        self.open = chat;
        let Some(c) = self.store.about(chat)? else { return Ok(()) };
        self.account(c.net()).ask(Ask::Open(c.key.clone()));
        let unread = self.store.read(chat)?;
        self.say_read(&c, unread)?;
        if c.unread < 0 { self.todo(Job::Mark { chat: c.key, what: Mark::Unread, on: false })?; }
        self.come(chat)
    }

    /// The pictures of the chat in front
    fn come(&mut self, chat: i64) -> Db<()> {
        for id in self.store.missing(chat, 30)? { if let Some(m) = self.store.message(id)? { self.load(id, m.kind, m.bytes, false); } }
        Ok(())
    }

    fn say_read(&mut self, c: &Chat, mut list: Vec<(String, String)>) -> Db<()> {
        if list.is_empty() { return Ok(()); }
        list.truncate(READ_AT_ONCE);
        // Whom the owner never answered, doesn't learn that somebody reads. Telegram leaves no choice.
        let visible = c.net() == Net::Telegram || (self.choice(RECEIPTS) != 0 && (c.group || self.store.spoke(c.id)?));
        self.todo(Job::Read { chat: c.key.clone(), list, visible })
    }

    fn mark(&mut self, chat: i64, what: &str, on: bool) -> Db<()> {
        let Some(c) = self.store.about(chat)? else { return Ok(()) };
        let (what, value) = match what {
            "archive" => (Mark::Archive, on.into()), "pin" => (Mark::Pin, if on { now() } else { 0 }), "mute" => (Mark::Mute, -i64::from(on)),
            "unread" => (Mark::Unread, -i64::from(on)), "block" => (Mark::Block, on.into()), _ => return Ok(()),
        };
        if what == Mark::Unread && !on { let list = self.store.read(chat)?; self.say_read(&c, list)?; } else { self.store.set(chat, what.into(), value)?; }
        self.todo(Job::Mark { chat: c.key, what, on })
    }

    // --- somebody to write to ---

    fn say_found(&mut self, search: Search, chat: [i64; 2]) { self.shell.say(&format!("found\n{}\n{}\n{}", search as u8, chat[0], chat[1])); }

    fn search(&mut self, written: &str, mcc: u16) -> Db<()> {
        self.find = None;
        let Some(number) = number::whole(written, mcc) else { self.say_found(Search::NotThere, [0; 2]); return Ok(()) };
        let number = format!("+{number}");
        let mut find = Find::default();
        for net in NETS {
            if self.account(net).link != Link::In { continue; }
            // Somebody that one has a chat with is surely there.
            if let Some(chat) = self.store.with_number(net, &number)? { find.chat[net as usize] = chat; }
            else if self.account(net).ready() { find.asked[net as usize] = self.account(net).ask(Ask::Find(number.clone())); }
            else { find.silent = true; }
        }
        self.find = Some(find);
        self.search_over();
        Ok(())
    }

    fn group(&mut self, net: Net, mcc: u16, name: &str, numbers: &str) -> Db<()> {
        let numbers: Vec<String> = numbers.split('\n').filter_map(|n| number::whole(n, mcc)).map(|n| format!("+{n}")).collect();
        let mut find = Find { silent: !self.account(net).ready(), ..Find::default() };
        find.asked[net as usize] = !find.silent && self.account(net).ask(Ask::Group { name: name.into(), numbers });
        self.find = Some(find);
        self.search_over();
        Ok(())
    }

    fn found(&mut self, net: Net, found: Result<Option<String>, ()>) -> Db<()> {
        let chat = match &found { Ok(Some(key)) => self.store.chat(key, Net::group(key))?, _ => 0 };
        self.now_or_never()?;
        let Some(find) = &mut self.find else { return Ok(()) };
        find.asked[net as usize] = false;
        find.silent |= found.is_err();
        if chat != 0 { find.chat[net as usize] = chat; }
        self.search_over();
        Ok(())
    }
    fn search_over(&mut self) {
        let Some(find) = self.find.take_if(|f| f.asked == [false; 2]) else { return };
        let how = if find.chat != [0; 2] { Search::Found } else if find.silent { Search::NoAnswer } else { Search::NotThere };
        self.say_found(how, find.chat);
    }

    // --- sending ---

    /// Signal calls a message by the millisecond of its writing, so no two may have the same.
    fn new_wid(&mut self, net: Net) -> String {
        self.last = now_ms().max(self.last + 1);
        if net == Net::Signal { self.last.to_string() } else { format!("~{}", self.last) }
    }

    pub fn put(&mut self, chat: i64, mut n: New, answers: i64) -> Db<Option<i64>> {
        let Some(c) = self.store.about(chat)? else { return Ok(None) };
        let net = c.net();
        n.wid = self.new_wid(net);
        (n.at, n.state, n.sender) = (now(), State::Sending, String::new());
        n.order = if net == Net::Signal { self.last } else { self.store.top(chat)? + 1 };
        if net == Net::Signal { n.vanish = c.vanish; }
        if answers != 0 && let Some(q) = self.store.message(answers)? {
            n.quote = Some(Quote { wid: q.wid, sender: q.sender, kind: q.kind, text: if q.kind == Kind::File { q.name } else { read::quote(&q.text) } });
        }
        self.told = None;
        let id = self.store.add(chat, &n)?;
        self.account_mut(net).now();
        // Writing to an archived chat brings it back.
        if c.archived { self.mark(chat, "archive", false)?; }
        Ok(id)
    }

    fn write(&mut self, chat: i64, answers: i64, text: &str) -> Db<()> {
        if text.trim().is_empty() { return Ok(()); }
        self.store.draft(chat, "")?;
        self.put(chat, New { text: read::words(text), ..New::default() }, answers).map(|_| ())
    }

    fn forward(&mut self, id: i64, chat: i64) -> Db<()> {
        let (Some(m), Some(c)) = (self.store.message(id)?, self.store.about(chat)?) else { return Ok(()) };
        if m.once || matches!(m.kind, Kind::Poll | Kind::Call | Kind::News | Kind::Deleted | Kind::Unknown) { return Ok(()); }
        let same = Net::of(&m.key) == c.net();
        let size = if m.kind.seen() { (m.width, m.height) } else { (0, 0) };
        let n = New { kind: m.kind, text: m.text.clone(), name: m.name.clone(), seconds: m.seconds, bytes: m.bytes, size, place: m.place, source: if same { m.source.clone() } else { vec![] },
                      preview: m.preview.clone(), forwarded: true, ..New::default() };
        let Some(new) = self.put(chat, n, 0)? else { return Ok(()) };
        if same { self.store.origin(new, &serde_json::to_string(&self.at(&m)).unwrap_or_default())?; }
        if !m.kind.has_file() { return Ok(()); }
        if m.file == File::Here as i64 { if self.media.copy(id, new) { self.store.file(new, File::Here)?; } }
        // The other network can't get at it, so it comes here first.
        else if !same { self.store.origin(new, &format!("#{id}"))?; self.ask(id, true); }
        Ok(())
    }

    /// What goes to the networks, and only while they listen
    fn keep_up(&mut self) {
        let now = Instant::now();
        let over: Vec<i64> = self.typing.iter().filter(|(_, t)| t.1 <= now).map(|(c, _)| *c).collect();
        for chat in over { self.typing_over(chat); }
        if self.ends.is_some_and(|t| t <= self::now()) { self.batch(|a| { for id in a.store.over(self::now())? { a.media.drop(id); a.store.delete(id)?; } Ok(()) }); }
        self.media.tick(&mut self.shell);
        self.call_tick();
        self.line(now);
        for net in NETS {
            let a = self.account(net);
            if a.again > now || a.link != Link::In || a.stopping { continue; }
            if a.line.is_none() { self.begin(net); continue; }
            if a.ready() && let Err(e) = self.hand_on(net) { log::error!("{e}"); }
        }
        if let Err(e) = self.loads() { log::error!("{e}"); }
        self.changed();
    }

    fn hand_on(&mut self, net: Net) -> Db<()> {
        for m in self.store.waiting()? {
            if Net::of(&m.key) != net || self.account(net).sending.contains(&m.id) || m.origin.starts_with('#') || self.media.waits_for(m.id) { continue; }
            let Some(c) = self.store.about(m.chat)? else { continue };
            self.pace.talks(clock());
            self.account_mut(net).sending.insert(m.id);
            let ask = if net == Net::Telegram && !m.wid.starts_with('~') { Ask::Check { chat: m.key, wid: m.wid } } else {
                let quote = match &m.quote { Some(wid) => self.target(net, &m.key, wid, None)?.map(|q| Quote { wid: q.wid, sender: q.sender, kind: q.kind, text: q.text }), None => None };
                let made = media::Made::from(&m.source);
                Ask::Send(Box::new(net::Out { id: m.id, chat: m.key, wid: m.wid, kind: m.kind, text: m.text, name: m.name, seconds: m.seconds, place: m.place, quote, vanish: c.vanish,
                    file: self.media.file(m.id), here: m.file == File::Here as i64, size: made.size, bars: made.bars, source: if made.size == (0, 0) { m.source } else { vec![] }, preview: m.preview,
                    forwarded: serde_json::from_str(&m.origin).ok() }))
            };
            self.account(net).ask(ask);
        }
        while self.account(net).doing.is_none() && let Some((id, words, tries)) = self.store.next_todo(net)? {
            let job = serde_json::from_str::<Job>(&words).ok().filter(|_| tries < TRIES);
            let Some(job) = job else { self.store.done(id)?; continue };
            if !self.account(net).ask(Ask::Do(id, job)) { break; }
            self.account_mut(net).doing = Some(id);
        }
        Ok(())
    }

    fn failed(&mut self, id: i64) -> Db<()> {
        if self.store.state(id, State::Failed)? && let Some(m) = self.store.message(id)? { self.event(1, m.chat, id, Net::of(&m.key)); }
        Ok(())
    }
    fn did(&mut self, net: Net, id: i64, done: bool) -> Db<()> {
        let a = self.account_mut(net);
        let online = a.ready() && !a.asks;
        if a.doing == Some(id) { a.doing = None; }
        if done { a.misses = 0; return self.store.done(id); }
        a.later();
        if online { self.store.tried(id) } else { Ok(()) }
    }

    // --- the connection ---

    fn next_look(&self) -> Instant {
        let (now, wall) = (Instant::now(), self::now());
        let mut all: Vec<Instant> = self.typing.values().map(|t| t.1).collect();
        let clock = clock();
        if self.accounts.iter().any(|a| a.link == Link::In) { all.extend(self.pace.next(clock).map(|t| now + Duration::from_millis((t - clock) as u64))); }
        all.extend(self.accounts.iter().filter_map(|a| a.asked).flat_map(|t| [t + ANSWERS, t + GIVES_UP]).filter(|t| *t > now));
        all.extend(self.accounts.iter().filter(|a| a.link == Link::In && a.again > now).map(|a| a.again));
        // A wall clock can be set, so it looks again after an hour at the latest.
        all.extend(self.call_ends());
        all.extend(self.ends.map(|t| now + Duration::from_secs((t - wall).clamp(0, 3600) as u64)));
        all.into_iter().min().unwrap_or(now + Duration::from_secs(3600)).max(now + Duration::from_millis(5))
    }

    /// The phone was woken for it, or a screen went on. A connection that broke off while the
    /// phone slept doesn't say so, and the next try may be far away.
    fn look_now(&mut self) {
        self.rest = None;
        if self.choice(STAY) == pace::ALWAYS { return self.beat(0); }
        self.pace.look(clock());
        for a in &mut self.accounts { a.caught_up = false; if !a.paused { a.ask(Ask::Look); } }
    }
    /// A sign of life, where one is due or where the last one is that old. The phone's alarm
    /// may come a little early.
    fn beat(&mut self, old: i64) {
        let now = clock();
        for net in NETS {
            let a = self.account_mut(net);
            let old = if old > 0 { old } else { BEAT[net as usize] - 5_000 };
            if a.ready() && !a.paused && a.asked.is_none_or(|t| t.elapsed() > GIVES_UP) && now - a.beat >= old && a.ask(Ask::Look) { (a.asked, a.beat) = (Some(Instant::now()), now); }
        }
    }

    /// Goes online and off again, and tells the shell whether the phone may sleep.
    fn line(&mut self, now: Instant) {
        let joining = self.accounts.iter().any(|a| a.link == Link::Joining);
        let works = |a: &Account| a.loading >= 0 || a.asked.is_some_and(|t| t + ANSWERS <= now && now < t + GIVES_UP) || (a.online == Online::Online && (!a.sending.is_empty() || a.doing.is_some()));
        let busy = self.visible || self.calls() || self.find.is_some() || self.media.busy() || self.accounts.iter().any(works);
        let (clock, here) = (clock(), || self.accounts.iter().enumerate().filter(|(_, a)| a.link == Link::In));
        let facts = pace::Now { stay: self.choice(STAY), busy, sounds: self.media.sounds(), lit: self.lit, some: here().any(|(_, a)| a.ready()), all: here().all(|(_, a)| a.ready() && a.caught_up),
            beat: here().filter(|(_, a)| a.ready()).map(|(i, a)| a.beat + BEAT[i]).min().unwrap_or(clock) };
        let none = here().next().is_none();
        let mut plan = self.pace.plan(clock, facts);
        if none { plan = pace::Plan { awake: facts.sounds, ..pace::Plan::default() }; }
        // While a code is on its way the screen goes dark, but the phone has to hear of it.
        plan.awake |= joining || self.calls();
        for net in NETS {
            let a = self.account_mut(net);
            if plan.again && a.link == Link::In && !a.ready() { a.ask(Ask::Look); }
            let on = plan.on || a.link == Link::Joining;
            if a.line.is_none() || on != a.paused { continue; }
            a.paused = !on;
            self.ask_online(net, on);
            self.say_account(net);
        }
        let rest = (plan.awake, plan.wakes);
        if self.rest != Some(rest) {
            self.rest = Some(rest);
            self.shell.say(&format!("awake\n{}\n{}", plan.awake as u8, plan.wakes.map_or(0, |t| ((t - clock) / 1000).max(1))));
        }
    }
}

#[cfg(test)]
#[path = "app-test.rs"]
mod tests;
