// Everything meets here: what WhatsApp sends, what the screens ask for, and the
// records between them. One thing happens after the other, and whatever takes
// long runs beside it and reports back with a Note.
#[path = "media.rs"]
pub mod media;
use crate::net::{self, Job, Ref};
use crate::read::{self, What, news};
use crate::shell::{Heard, Shell};
use crate::store::{Chat, Field, File, Kind, Message, New, State, Store, TextField, is_group, is_lid};
use crate::number;
use crate::pace::{self, Pace};
use media::Media;
use std::collections::{HashMap, HashSet};
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::time::Duration;
use tokio::sync::{mpsc, oneshot};
use tokio::time::Instant;
use wacore::proto_helpers::MessageExt;
use wacore::stanza::groups::GroupNotificationAction as Act;
use wacore::types::call::CallAction;
use wacore::types::events::{ConnectFailureReason, Event, EventInterest, EventHandler, EventKind, InboundMessage, LazyHistorySync, UnavailableType, DecryptFailMode};
use wacore::types::message::MessageSource;
use wacore::types::presence::{ChatActivity, ReceiptType};
use wacore_binary::{Jid, JidExt};
use waproto::{codec, whatsapp as wa};
use whatsapp_rust::prelude::*;
use whatsapp_rust::{Client, InboundDurabilityHook, PresencePolicy};

pub enum Note {
    /// Answered once they are in the records. Only then WhatsApp forgets them.
    Messages(Vec<InboundMessage>, Option<oneshot::Sender<bool>>),
    Event(Arc<Event>),
    Built(Result<Engine, String>),
    Sent(i64, Result<(), String>),
    Did(i64, Result<(), String>),
    Uploaded(i64, Result<Vec<u8>, String>),
    Found(Option<(String, String)>, bool), // the number's address and the hidden one. Or whether WhatsApp answered at all
    About(i64, String),
    Group(String, Box<Group>),
    Media(media::Done),
    Stopped,
    /// The phone goes off, or the service gets a new version.
    Quit,
}

/// Parts of the history, which is read beside the rest. Few at a time, since a
/// busy account has hundreds of megabytes of it.
pub enum Past { Chat(Box<wa::Conversation>), Rest(Box<wa::HistorySync>), End(i32) }

pub struct Group { name: String, about: String, people: Vec<(Jid, Option<Jid>, bool)>, closed: bool, vanish: i64 }

pub struct Engine { client: Arc<Client>, bot: BotHandle }

#[derive(Clone, Copy, PartialEq, Debug)] enum Link { Unlinked = 1, Linking, Linked }
#[derive(Clone, Copy, PartialEq, Debug)] enum Online { Offline, Connecting, Online }
#[derive(Clone, Copy, PartialEq, Debug)] enum Trouble { Fine, LoggedOut, Banned, Passkey, Outdated, NoLink, NoRoom }

// enum wa_choice, and one that the screens don't have
pub const STAY: i64 = 0;
pub const RECEIPTS: i64 = 1;
pub const LOAD: i64 = 2;
pub const GROUPS: i64 = 3;
const LINKED: i64 = 100;
pub const DEFAULTS: [i64; 4] = [pace::SOMETIMES, 1, 1, 1];

const HISTORY: Duration = Duration::from_secs(120); // without another part of it
const TYPING: Duration = Duration::from_secs(25);

#[derive(Default)]
struct Me { name: String, pn: String, lid: String }

pub struct App {
    dir: PathBuf,
    store: Store,
    shell: Shell,
    notes: mpsc::UnboundedSender<Note>,
    past: mpsc::Sender<Past>,
    engine: Option<Engine>,
    link: Link, online: Online, trouble: Trouble,
    code: String, typed: String, number: String,
    loading: i64,
    me: Me,
    open: i64,        // The chat in front
    visible: bool,    // The tool is on the screen
    lit: bool,        // So is the screen
    wifi: bool,
    typing: HashMap<i64, (String, Instant)>,
    told: Option<Instant>,     // that the owner writes
    doing: Option<i64>,
    sending: Option<i64>,
    unacknowledged: HashMap<String, i64>,
    uploading: HashSet<i64>,
    groups: HashSet<String>,   // asked for
    paused: bool,
    pace: Pace,
    rest: (bool, bool),        // What the shell knows of it
    again: Instant,            // when to go on with what waits to be sent
    history: Option<Instant>,  // when the older messages are over at the latest
    seen: i64,
    emptied: bool,
    pub media: Media,
}

struct Hook(mpsc::UnboundedSender<Note>);
#[async_trait::async_trait]
impl InboundDurabilityHook for Hook {
    async fn on_messages(&self, _client: Arc<Client>, batch: &[InboundMessage]) -> whatsapp_rust::HookResult<()> {
        let (done, wait) = oneshot::channel();
        self.0.send(Note::Messages(batch.to_vec(), Some(done))).map_err(|_| "closing")?;
        match wait.await { Ok(true) => Ok(()), _ => Err("not written down".into()) }
    }
}

struct Events(mpsc::UnboundedSender<Note>);
impl EventHandler for Events {
    fn handle_event(&self, event: Arc<Event>) { let _ = self.0.send(Note::Event(event)); }
    fn interest(&self) -> EventInterest {
        use EventKind::*;
        EventInterest::of(&[Connected, Disconnected, PairSuccess, PairError, LoggedOut, PairingQrCode, PairingCode, PairingCodeError, PairingQrCodesExhausted,
            QrScannedWithoutMultidevice, ClientOutdated, Messages, Receipt, ServerAck, UndecryptableMessage, ChatPresence, GroupUpdate, ContactUpdate,
            ContactRemoved, IncomingCall, MissedCall, CallEndedElsewhere, SelfPushNameUpdated, PinUpdate, MuteUpdate, ArchiveUpdate, StarUpdate,
            MarkChatAsReadUpdate, DeleteChatUpdate, ClearChatUpdate, DeleteMessageForMeUpdate, HistorySync, TemporaryBan, ConnectFailure,
            DisappearingModeChanged, PairPasskeyRequest, PairPasskeyError, OfflineSyncCompleted])
    }
}

async fn build(dir: PathBuf, notes: mpsc::UnboundedSender<Note>, number: Option<String>) -> Result<Engine, String> {
    let store = SqliteStore::open(dir.join("session.db").to_str().ok_or("path")?).await.map_err(|e| e.to_string())?;
    let mut past = wa::device_props::HistorySyncConfig::default();
    past.recent_sync_days_limit = Some(90);
    past.storage_quota_mb = Some(200);
    let mut bot = Bot::builder().with_backend(store)
        // What the other phone calls this one in its list of linked devices
        .with_device_props(wacore::store::DevicePropsOverride::new().with_os("OpenFlip").with_platform_type(wa::device_props::PlatformType::DESKTOP)
            .with_require_full_sync(false).with_history_sync_config(past))
        .with_presence_policy(PresencePolicy::Manual)
        // A fourth of the usual. Each is made here, by a slow processor.
        .with_wanted_pre_key_count(200)
        .with_inbound_durability_hook(Hook(notes.clone()))
        .with_event_handler(Events(notes));
    if let Some(number) = number {
        let mut o = whatsapp_rust::pair_code::PairCodeOptions::default();
        o.phone_number = number;
        bot = bot.with_pair_code(o);
    }
    let bot = bot.build().await.map_err(|e| e.to_string())?;
    Ok(Engine { client: bot.client(), bot: bot.spawn() })
}

pub fn now() -> i64 { std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_secs() as i64).unwrap_or(0) }
fn bare(jid: &Jid) -> String { jid.to_non_ad_string() }
fn chat_like(jid: &Jid) -> bool { jid.is_group() || jid.is_pn() || jid.is_lid() }
fn clean(jid: &str) -> String { jid.parse::<Jid>().map(|j| bare(&j)).unwrap_or_default() }

type Db<T> = rusqlite::Result<T>;

impl App {
    pub fn new(dir: &Path, shell: Shell, notes: mpsc::UnboundedSender<Note>, past: mpsc::Sender<Past>) -> Db<App> {
        let store = Store::open(&dir.join("chats.db"))?;
        let linked = store.choice(LINKED)? == Some(1);
        let media = Media::new(dir, notes.clone());
        Ok(App {
            dir: dir.into(), store, shell, notes, past, engine: None, link: if linked { Link::Linked } else { Link::Unlinked }, online: Online::Offline,
            trouble: Trouble::Fine, code: String::new(), typed: String::new(), number: String::new(), loading: -1, me: Me::default(), open: 0, visible: false,
            lit: false, wifi: true, typing: HashMap::new(), told: None, doing: None, sending: None, unacknowledged: HashMap::new(), uploading: HashSet::new(),
            groups: HashSet::new(), paused: false, pace: Pace::new(Instant::now()), rest: (false, false), again: Instant::now(), history: None, seen: 0, emptied: false, media,
        })
    }

    pub async fn run(mut self, mut notes: mpsc::UnboundedReceiver<Note>, mut past: mpsc::Receiver<Past>) {
        if self.link == Link::Linked { self.start(None); }
        loop {
            let wait = self.next_look();
            tokio::select! {
                biased;
                heard = self.shell.next() => match heard {
                    Heard::Came => { self.hello(); }
                    Heard::Went => { self.visible = false; self.open = 0; self.media.stop_all(); self.presence(); }
                    Heard::Said(words, file) => self.batch(|a| a.command(&words, file)),
                },
                Some(note) = notes.recv() => {
                    if matches!(note, Note::Quit) { return self.quit(notes).await; }
                    let note = match note { Note::Media(d) if self.media.light(&d) => { self.media.said(d); self.media.tick(&mut self.shell); self.line(Instant::now()); continue } n => n };
                    let mut answers = vec![];
                    let ok = self.store.begin().is_ok();
                    let mut note = Some(note);
                    // All that is there already, in one go. A few hundred names come at once after linking.
                    for _ in 0..200 {
                        match note.take() { Some(n) => self.note(n, &mut answers), None => break }
                        note = notes.try_recv().ok();
                    }
                    if let Some(n) = note { let _ = self.notes.send(n); }
                    let ok = ok && self.store.commit().is_ok();
                    if !ok { self.store.give_up(); self.trouble = Trouble::NoRoom; self.status(); }
                    for (answer, good) in answers { let _ = answer.send(ok && good); }
                    self.changed();
                }
                Some(part) = past.recv() => self.batch(|a| a.history(part)),
                _ = tokio::time::sleep_until(wait) => {}
            }
            self.keep_up();
            if self.link == Link::Unlinked && self.engine.is_none() && !self.shell.here() && self.trouble != Trouble::NoRoom { return; }
        }
    }

    fn batch(&mut self, work: impl FnOnce(&mut App) -> Db<()>) {
        let done = self.store.begin().and_then(|_| work(self)).and_then(|_| self.store.commit());
        if let Err(e) = done { log::error!("{e}"); self.store.give_up(); }
        self.changed();
    }

    /// The screens look at the records again.
    fn changed(&mut self) {
        // What was deleted would stay in the file, readable for whoever gets hold of the phone.
        if std::mem::take(&mut self.emptied) && let Err(e) = self.store.vacuum() { log::error!("{e}"); }
        let now = self.store.changes();
        if now != self.seen { self.seen = now; self.shell.say("changed"); }
    }

    fn hello(&mut self) {
        self.status();
        self.media.say_audio(&mut self.shell);
        self.rest = (false, false);
        for (chat, (who, _)) in &self.typing { self.shell.say(&format!("typing\n{chat}\n{who}")); }
        self.shell.say("changed");
    }

    fn status(&mut self) {
        let number = crate::store::number_of(&self.me.pn);
        let size = self.media.size();
        self.shell.say(&format!("status\n{}\n{}\n{}\n{}\n{size}\n{}\n{}\n{number}\n{}", self.link as u8, self.online as u8, self.trouble as u8, self.loading,
            self.code, self.typed, self.me.name));
    }

    fn set(&mut self, link: Link, trouble: Trouble) {
        self.link = link; self.trouble = trouble;
        if link != Link::Linking { self.code.clear(); self.typed.clear(); }
        self.status();
    }

    fn start(&mut self, number: Option<String>) {
        let (dir, notes) = (self.dir.clone(), self.notes.clone());
        self.online = Online::Connecting;
        self.paused = false;
        self.pace.look(Instant::now());
        tokio::spawn(async move { let b = build(dir, notes.clone(), number).await; let _ = notes.send(Note::Built(b)); });
    }

    /// Ends the talk with WhatsApp. Forget takes this phone off the other one's list too.
    fn stop(&mut self, forget: bool, then_wipe: bool) {
        self.online = Online::Offline;
        (self.doing, self.sending) = (None, None);
        self.unacknowledged.clear();
        self.uploading.clear();
        let engine = self.engine.take();
        let (dir, notes) = (self.dir.clone(), self.notes.clone());
        tokio::spawn(async move {
            if let Some(e) = engine {
                if forget { let _ = tokio::time::timeout(Duration::from_secs(10), e.client.logout()).await; }
                let _ = tokio::time::timeout(Duration::from_secs(10), e.bot.shutdown()).await;
            }
            if then_wipe { for end in ["", "-wal", "-shm", "-journal"] { let _ = std::fs::remove_file(dir.join(format!("session.db{end}"))); } }
            let _ = notes.send(Note::Stopped);
        });
    }

    /// It says goodbye, and what WhatsApp has sent by then is written down.
    async fn quit(mut self, mut notes: mpsc::UnboundedReceiver<Note>) {
        self.media.stop_all();
        if self.engine.is_none() { return; }
        self.stop(false, false);
        let end = Instant::now() + Duration::from_secs(8);
        while let Ok(Some(note)) = tokio::time::timeout_at(end, notes.recv()).await {
            if matches!(note, Note::Stopped) { return; }
            let mut answers = vec![];
            let ok = self.store.begin().is_ok();
            self.note(note, &mut answers);
            let ok = self.store.commit().is_ok() && ok;
            for (answer, good) in answers { let _ = answer.send(ok && good); }
        }
    }

    /// The account is gone from this phone, so its chats go too.
    fn wipe(&mut self, trouble: Trouble, forget: bool) {
        self.stop(forget, true);
        if let Err(e) = self.store.wipe() { log::error!("{e}"); }
        self.emptied = true;
        self.media.wipe();
        self.me = Me::default();
        self.typing.clear();
        self.groups.clear();
        self.open = 0;
        self.loading = -1;
        self.set(Link::Unlinked, trouble);
    }

    fn client(&self) -> Option<&Arc<Client>> { self.engine.as_ref().map(|e| &e.client).filter(|_| self.online == Online::Online) }

    fn me(&mut self) {
        let Some(e) = &self.engine else { return };
        let of = |j: Option<Jid>| j.map(|j| bare(&j)).unwrap_or_default();
        self.me = Me { name: e.client.push_name(), pn: of(e.client.pn()), lid: of(e.client.lid()) };
        let _ = self.store.learn(&self.me.lid, &self.me.pn);
    }
    fn is_me(&self, jid: &str) -> bool { !jid.is_empty() && (jid == self.me.pn || jid == self.me.lid) }

    pub fn choice(&self, n: i64) -> i64 { self.store.choice(n).ok().flatten().unwrap_or(DEFAULTS.get(n as usize).copied().unwrap_or(0)) }

    // --- what WhatsApp says ---

    fn note(&mut self, note: Note, answers: &mut Vec<(oneshot::Sender<bool>, bool)>) {
        let done = match note {
            Note::Messages(list, answer) => {
                let mut good = true;
                for m in &list {
                    if let Err(e) = self.message(m) { log::error!("{e}"); good = false; }
                }
                if let Some(answer) = answer { answers.push((answer, good)); }
                Ok(())
            }
            Note::Event(event) => self.event(&event),
            Note::Built(Ok(engine)) => {
                if self.link == Link::Unlinked { self.engine = Some(engine); self.stop(false, true); }
                else { self.engine = Some(engine); self.me(); self.status(); }
                Ok(())
            }
            Note::Built(Err(e)) => { log::error!("{e}"); self.online = Online::Offline; self.again = Instant::now() + Duration::from_secs(60); if self.link == Link::Linking { self.set(Link::Unlinked, Trouble::NoLink); } Ok(()) }
            Note::Sent(id, result) => self.sent(id, result),
            Note::Did(id, result) => self.did(id, result),
            Note::Uploaded(id, result) => self.uploaded(id, result),
            Note::Found(found, answered) => self.found(found, answered),
            Note::About(chat, text) => self.store.set_text(chat, TextField::About, &text).map(|_| ()),
            Note::Group(jid, group) => self.group(&jid, *group),
            Note::Media(done) => self.media_done(done),
            Note::Stopped | Note::Quit => Ok(()),
        };
        if let Err(e) = done { log::error!("{e}"); }
    }

    /// Both addresses of each person that a message names, as far as it has them.
    fn learn(&self, a: &Jid, b: Option<&Jid>) -> Db<()> {
        let Some(b) = b else { return Ok(()) };
        if a.is_lid() && b.is_pn() { self.store.learn(&bare(a), &bare(b)) } else if b.is_lid() && a.is_pn() { self.store.learn(&bare(b), &bare(a)) } else { Ok(()) }
    }

    fn chat_of(&self, s: &MessageSource) -> Db<Option<(i64, String)>> {
        if !chat_like(&s.chat) { return Ok(None); }
        let who = if s.is_from_me { String::new() } else { bare(&s.sender) };
        self.learn(&s.sender, s.sender_alt.as_ref())?;
        if s.is_from_me { self.learn(&s.chat, s.recipient_alt.as_ref())?; }
        let chat = self.store.chat(&bare(&s.chat))?;
        self.store.addressed(chat, &bare(&s.chat))?;
        Ok(Some((chat, who)))
    }

    fn mentions_me(&self, m: &wa::Message) -> bool {
        m.get_base_message().context_info().is_some_and(|c| c.mentioned_jid.iter().any(|j| self.is_me(&clean(j))) || c.participant.as_deref().is_some_and(|p| self.is_me(&clean(p))))
    }

    fn message(&mut self, m: &InboundMessage) -> Db<()> {
        let info = &m.info;
        let Some((chat, who)) = self.chat_of(&info.source)? else { return Ok(()) };
        if !who.is_empty() && !info.push_name.is_empty() { self.store.named(&who, "", &info.push_name)?; }
        let at = info.timestamp.as_secs();
        match read::what(&m.message) {
            What::Nothing => {}
            What::New(mut n) => {
                let c = self.store.about(chat)?.unwrap_or_default();
                let front = self.visible && self.open == chat;
                n.id = info.id.to_string();
                n.address = if who.is_empty() { String::new() } else { bare(&info.source.sender) };
                n.sender = who.clone();
                n.at = at;
                n.state = if who.is_empty() { State::Sent } else { State::Received };
                n.counts = !who.is_empty() && !front;
                n.mentions = n.counts && c.group && self.mentions_me(&m.message);
                if let Some(q) = &mut n.quote { let s = clean(&q.sender); q.sender = if self.is_me(&s) { String::new() } else { s }; }
                let Some(id) = self.store.add(chat, &n)? else { return Ok(()) };
                self.typing_over(chat);
                if who.is_empty() { self.store.read(chat)?; } // Answered on another device, so it was read there
                else if front { self.say_read(chat, vec![(n.address.clone(), n.id.clone())])?; }
                if !who.is_empty() { self.announce(&c, id, &n, front); }
                let vanish = m.ephemeral_expiration.unwrap_or(0) as i64;
                if vanish != c.vanish && !c.group { self.store.set(chat, Field::Vanish, vanish)?; }
                if c.group && c.title.is_empty() { self.ask_group(&c.jid); }
                self.load(id, n.kind, n.bytes, c.muted);
            }
            What::Edit { id, text } => if let Some(was) = self.target(chat, &id)? && was.sender == self.same(&who) { self.store.edit(was.id, &text)?; },
            What::TakeBack(key) => {
                let id = key.id.as_deref().unwrap_or("");
                if let Some(was) = self.target(chat, id)? && (was.sender == self.same(&who) || (is_group(&was.jid) && self.store.is_admin(chat, &who)?)) {
                    self.media.drop(was.id);
                    self.store.take_back(was.id)?;
                }
            }
            What::React { to, emoji } => if let Some(was) = self.target(chat, to.id.as_deref().unwrap_or(""))? { self.store.react(was.id, &who, &emoji, at)?; },
            What::Vote(v) => self.vote(chat, &who, &info.source, &v, at)?,
            What::Vanish(seconds) => { self.store.set(chat, Field::Vanish, seconds)?; self.news(chat, &who, &info.id, at, format!("{}\n{seconds}", news::VANISH))?; }
        }
        Ok(())
    }

    fn same(&self, jid: &str) -> String { self.store.same(jid).unwrap_or_else(|_| jid.into()) }
    fn target(&self, chat: i64, wid: &str) -> Db<Option<Message>> { match self.store.by_wid(chat, wid, None)? { Some(id) => self.store.message(id), None => Ok(None) } }

    fn news(&mut self, chat: i64, who: &str, id: &str, at: i64, text: String) -> Db<()> {
        self.store.add(chat, &New { id: id.into(), sender: who.into(), at, kind: Kind::News, text, ..New::default() }).map(|_| ())
    }

    fn vote(&mut self, chat: i64, who: &str, source: &MessageSource, v: &wa::message::PollUpdateMessage, at: i64) -> Db<()> {
        let Some(poll) = self.target(chat, v.poll_creation_message_key.id.as_deref().unwrap_or(""))? else { return Ok(()) };
        let Some(secret) = secret(&poll.proto) else { return Ok(()) };
        // The key is made from both addresses, and either can be the number or the hidden one.
        let of = |a: &str, mine: bool| if mine { vec![self.me.lid.clone(), self.me.pn.clone()] } else { vec![a.to_string(), self.same(a), self.store.hidden(a).unwrap_or_default()] };
        let voters = { let mut l = of(&bare(&source.sender), who.is_empty()); l.extend(source.sender_alt.as_ref().map(bare)); l };
        for creator in of(&poll.address, poll.sender.is_empty()) {
            for voter in &voters {
                let (Ok(c), Ok(p)) = (creator.parse::<Jid>(), voter.parse::<Jid>()) else { continue };
                let (Some(payload), Some(iv)) = (v.vote.enc_payload.as_deref(), v.vote.enc_iv.as_deref()) else { return Ok(()) };
                let cipher = wacore::poll::PollVoteCiphertext { enc_payload: payload, enc_iv: iv };
                let (c, p) = (bare(&c), bare(&p));
                let way = wacore::poll::PollVoteAddressing { poll_creator_jid: &c, voter_jid: &p };
                if let Ok(chosen) = wacore::poll::decrypt_poll_vote_with_fallback(cipher, &secret, &poll.wid, way, None) {
                    let bits = self.store.answers(poll.id)?.iter().enumerate().filter(|(_, a)| chosen.contains(&a.1)).fold(0, |b, (i, _)| b | 1 << i);
                    self.store.vote(poll.id, who, bits, v.sender_timestamp_ms.unwrap_or(at * 1000))?;
                    return Ok(());
                }
            }
        }
        log::warn!("A vote that nobody can read");
        Ok(())
    }

    /// A sound and a notice, if the owner wants one. The screens know how.
    fn announce(&mut self, c: &Chat, id: i64, n: &New, front: bool) {
        if front || c.archived || c.blocked || matches!(n.kind, Kind::News | Kind::Call) { return; }
        if (c.muted != 0 && !(c.muted > 0 && c.muted < now())) && !n.mentions { return; }
        if c.group && !n.mentions && self.choice(GROUPS) == 0 { return; }
        self.shell.say(&format!("event\n0\n{}\n{id}", c.id));
        if !c.group || n.mentions { self.pace.talks(Instant::now()); }
    }

    fn event(&mut self, event: &Arc<Event>) -> Db<()> {
        match &**event {
            Event::Messages(batch) => if !batch.hook_committed { for m in batch { self.message(m)?; } },
            Event::PairingQrCode(q) => { self.code = q.code.clone(); self.typed.clear(); self.link = Link::Linking; self.online = Online::Online; self.status(); }
            Event::PairingCode(c) => { self.typed = c.code.clone(); self.code.clear(); self.link = Link::Linking; self.status(); }
            Event::PairSuccess(p) => {
                self.store.choose(LINKED, 1)?;
                (self.me.pn, self.me.lid) = (bare(&p.id), bare(&p.lid));
                self.me();
                self.loading = 0; self.history = Some(Instant::now() + HISTORY); self.set(Link::Linked, Trouble::Fine);
            }
            Event::PairError(_) | Event::PairingCodeError(_) | Event::PairingQrCodesExhausted(_) | Event::QrScannedWithoutMultidevice(_) if self.link == Link::Linking => {
                self.stop(false, true);
                self.set(Link::Unlinked, Trouble::NoLink);
            }
            Event::PairPasskeyRequest(_) | Event::PairPasskeyError(_) => { self.stop(false, true); self.set(Link::Unlinked, Trouble::Passkey); }
            Event::Connected(_) => {
                if self.link != Link::Linked { return Ok(()); }
                self.online = Online::Online;
                self.trouble = Trouble::Fine;
                self.me();
                self.presence();
                self.status();
            }
            Event::Disconnected(_) => {
                self.online = if self.paused { Online::Offline } else { Online::Connecting };
                (self.doing, self.sending) = (None, None);
                self.unacknowledged.clear();
                self.status();
            }
            Event::LoggedOut(why) => if self.link == Link::Linked {
                let trouble = if matches!(why.reason, ConnectFailureReason::AccountLocked | ConnectFailureReason::TempBanned) { Trouble::Banned } else { Trouble::LoggedOut };
                self.wipe(trouble, false);
                self.shell.say("event\n4\n0\n0");
            } else if self.engine.is_some() { self.stop(false, true); self.set(Link::Unlinked, Trouble::NoLink); },
            Event::TemporaryBan(_) => { self.trouble = Trouble::Banned; self.again = Instant::now() + Duration::from_secs(3600); self.status(); }
            Event::ClientOutdated(_) => { self.trouble = Trouble::Outdated; self.status(); }
            Event::ConnectFailure(f) => { log::warn!("WhatsApp refused: {:?}", f.reason); }
            Event::SelfPushNameUpdated(_) => { self.me(); self.presence(); self.status(); }
            Event::Receipt(r) => self.receipt(r)?,
            Event::ServerAck(a) => if a.class.as_deref() == Some("message") && let Some(id) = self.unacknowledged.remove(&a.id) {
                if a.error.is_none() { self.store.state(id, State::Sent)?; } else { log::warn!("Refused: {:?}", a.error); self.failed(id)?; }
            },
            Event::UndecryptableMessage(u) => {
                if u.decrypt_fail_mode == DecryptFailMode::Hide || u.info.source.is_from_me { return Ok(()); }
                let Some((chat, who)) = self.chat_of(&u.info.source)? else { return Ok(()) };
                // It usually comes again in a readable form and then takes this one's place.
                let once = u.unavailable_type == UnavailableType::ViewOnce;
                let n = New { id: u.info.id.to_string(), sender: who, address: bare(&u.info.source.sender), at: u.info.timestamp.as_secs(),
                              kind: if once { Kind::Once } else { Kind::Unknown }, name: if once { String::new() } else { "later".into() }, counts: once, ..New::default() };
                self.store.add(chat, &n)?;
            }
            Event::ChatPresence(p) => {
                let Some((chat, who)) = self.chat_of(&p.source)? else { return Ok(()) };
                if matches!(p.state, ChatActivity::Idle) || who.is_empty() { self.typing_over(chat); } else {
                    let who = self.same(&who);
                    self.shell.say(&format!("typing\n{chat}\n{who}"));
                    self.typing.insert(chat, (who, Instant::now() + TYPING));
                }
            }
            Event::ContactUpdate(c) => {
                let a = &c.action;
                let jid = bare(&c.jid);
                if let Some(lid) = &a.lid_jid { self.store.learn(&clean(lid), &jid)?; }
                if let Some(pn) = &a.pn_jid { self.store.learn(&jid, &clean(pn))?; }
                let name = a.full_name.as_deref().or(a.first_name.as_deref()).unwrap_or("");
                self.store.named(&jid, name, "")?;
            }
            Event::ContactRemoved(c) => self.store.unname(&bare(&c.jid))?,
            Event::PinUpdate(u) => self.field(&u.jid, Field::Pinned, if u.action.pinned == Some(true) { u.timestamp.as_secs() } else { 0 })?,
            Event::ArchiveUpdate(u) => self.field(&u.jid, Field::Archived, (u.action.archived == Some(true)).into())?,
            Event::MuteUpdate(u) => self.field(&u.jid, Field::Muted, match (u.action.muted, u.action.mute_end_timestamp) {
                (Some(true), Some(end)) if end > 0 => end / 1000, (Some(true), _) => -1, _ => 0,
            })?,
            Event::MarkChatAsReadUpdate(u) => if let Some(chat) = self.store.find(&bare(&u.jid))? {
                if u.action.read == Some(true) { self.store.read(chat)?; } else { self.store.set(chat, Field::Unread, -1)?; }
            },
            Event::StarUpdate(u) => if let Some(m) = self.hit(&u.chat_jid, &u.message_id)? { self.store.star(m, u.action.starred == Some(true))?; },
            Event::DeleteMessageForMeUpdate(u) => if let Some(m) = self.hit(&u.chat_jid, &u.message_id)? { self.media.drop(m); self.store.delete(m)?; },
            Event::DeleteChatUpdate(u) => self.emptied(&u.jid, false)?,
            Event::ClearChatUpdate(u) => self.emptied(&u.jid, !u.delete_starred)?,
            Event::DisappearingModeChanged(_) => {}
            Event::GroupUpdate(g) => self.group_news(g)?,
            Event::IncomingCall(c) => {
                let (pn, video, group) = match &c.action {
                    CallAction::Offer { caller_pn, is_video, group_jid, .. } => (caller_pn.clone(), *is_video, group_jid.clone()),
                    CallAction::OfferNotice { is_video, .. } => (None, *is_video, None),
                    _ => return Ok(()),
                };
                let _ = video;
                if c.offline || c.call_ended { return Ok(()); }
                self.learn(&c.from, pn.as_ref())?;
                let chat = self.store.chat(&bare(group.as_ref().unwrap_or(&c.from)))?;
                self.shell.say(&format!("event\n2\n{chat}\n0"));
            }
            Event::MissedCall(c) => if chat_like(&c.from) {
                let jid = bare(&c.from);
                let chat = self.store.chat(&jid)?;
                let n = New { id: c.call_id.clone(), sender: if is_group(&jid) { String::new() } else { jid }, at: c.timestamp.as_secs(), kind: Kind::Call, counts: true, ..New::default() };
                if let Some(id) = self.store.add(chat, &n)? { self.shell.say(&format!("event\n3\n{chat}\n{id}")); }
            },
            Event::CallEndedElsewhere(c) => if let Some(chat) = self.store.find(&bare(&c.from))? { self.shell.say(&format!("event\n5\n{chat}\n0")); },
            Event::HistorySync(_) => {
                let (event, past) = (event.clone(), self.past.clone());
                tokio::task::spawn_blocking(move || if let Event::HistorySync(h) = &*event && let Err(e) = unpack(h, &past) { log::warn!("History: {e}"); });
            }
            Event::OfflineSyncCompleted(_) => { self.pace.caught_up(Instant::now()); if self.loading >= 0 && self.loading < 1 { self.loading = 1; self.status(); } }
            _ => {}
        }
        Ok(())
    }

    fn field(&mut self, jid: &Jid, field: Field, value: i64) -> Db<()> {
        if !chat_like(jid) { return Ok(()); }
        let chat = self.store.chat(&bare(jid))?;
        self.store.set(chat, field, value).map(|_| ())
    }
    fn hit(&self, chat: &Jid, id: &str) -> Db<Option<i64>> { match self.store.find(&bare(chat))? { Some(chat) => self.store.by_wid(chat, id, None), None => Ok(None) } }
    fn emptied(&mut self, jid: &Jid, keep_starred: bool) -> Db<()> {
        if let Some(chat) = self.store.find(&bare(jid))? { for id in self.store.clear(chat, keep_starred)? { self.media.drop(id); } }
        Ok(())
    }

    fn receipt(&mut self, r: &wacore::types::events::Receipt) -> Db<()> {
        let Some(chat) = self.store.find(&bare(&r.source.chat))? else { return Ok(()) };
        let who = bare(&r.source.sender);
        self.learn(&r.source.sender, r.source.sender_alt.as_ref())?;
        match r.r#type {
            ReceiptType::ReadSelf | ReceiptType::PlayedSelf => { self.store.read_until(chat, &r.message_ids.iter().map(|i| i.to_string()).collect::<Vec<_>>())?; }
            ReceiptType::Delivered | ReceiptType::Read | ReceiptType::Played => {
                // The owner's other devices send them too, but only people count.
                if self.is_me(&who) && !self.is_me(&bare(&r.source.chat)) { return Ok(()); }
                let state = if r.r#type == ReceiptType::Delivered { State::Delivered } else { State::Read };
                for id in &r.message_ids {
                    self.store.receipt(chat, id, &who, state)?;
                    if r.r#type == ReceiptType::Played && let Some(m) = self.store.by_wid(chat, id, Some(""))? { self.store.heard(m)?; }
                }
            }
            _ => {}
        }
        Ok(())
    }

    fn typing_over(&mut self, chat: i64) { if self.typing.remove(&chat).is_some() { self.shell.say(&format!("typing\n{chat}\n")); } }

    // --- groups ---

    fn group_news(&mut self, g: &wacore::types::events::GroupUpdate) -> Db<()> {
        let jid = bare(&g.group_jid);
        let chat = self.store.chat(&jid)?;
        let who = g.participant.as_ref().map(bare).unwrap_or_default();
        if let Some(p) = &g.participant { self.learn(p, g.participant_pn.as_ref())?; }
        let who_or_me = if self.is_me(&who) { String::new() } else { who.clone() };
        let list = |people: &[wacore::stanza::groups::GroupParticipantInfo]| -> Db<Vec<String>> {
            let mut out = vec![];
            for p in people { self.learn(&p.jid, p.phone_number.as_ref().or(p.lid.as_ref()))?; out.push(bare(&p.jid)); }
            Ok(out)
        };
        let text = match &*g.action {
            Act::Add { participants, .. } => { let l = list(participants)?; if l.len() == 1 && l[0] == who { format!("{}\n{who}", news::JOINED) } else { format!("{}\n{}", news::ADDED, l.join("\n")) } }
            Act::Remove { participants, .. } => { let l = list(participants)?; if l.len() == 1 && l[0] == who { format!("{}\n{who}", news::LEFT) } else { format!("{}\n{}", news::REMOVED, l.join("\n")) } }
            Act::Subject { subject, .. } => { self.store.set_text(chat, TextField::Name, subject)?; format!("{}\n{subject}", news::NAMED) }
            Act::Description { description, .. } => { self.store.set_text(chat, TextField::About, description.as_deref().unwrap_or(""))?; news::ABOUT.into() }
            Act::Announce => { self.store.set(chat, Field::Closed, 1)?; news::CLOSED.into() }
            Act::NotAnnounce => { self.store.set(chat, Field::Closed, 0)?; news::OPENED.into() }
            Act::Ephemeral { expiration, .. } => { self.store.set(chat, Field::Vanish, (*expiration).into())?; format!("{}\n{expiration}", news::VANISH) }
            Act::Create { .. } => news::MADE.into(),
            Act::Promote { .. } | Act::Demote { .. } | Act::Modify { .. } => String::new(),
            _ => return Ok(()),
        };
        if !text.is_empty() {
            let id = format!("{}-{}", g.notification_id.as_deref().unwrap_or("news"), g.action_index);
            self.news(chat, &who_or_me, &id, g.timestamp.as_secs(), text)?;
        }
        self.groups.remove(&jid);
        self.ask_group(&jid);
        Ok(())
    }

    fn ask_group(&mut self, jid: &str) {
        let Some(client) = self.client().cloned() else { return };
        if !self.groups.insert(jid.to_string()) { return; }
        let (notes, jid) = (self.notes.clone(), jid.to_string());
        tokio::spawn(async move {
            let Ok(j) = jid.parse::<Jid>() else { return };
            match client.groups().fetch_metadata(&j).await {
                Ok(m) => {
                    let g = Group {
                        name: m.subject.unwrap_or_default(), about: m.description.unwrap_or_default(), closed: m.is_announcement,
                        vanish: m.ephemeral.and_then(|e| e.expiration).unwrap_or(0).into(),
                        people: m.participants.into_iter().map(|p| { let admin = p.is_admin(); let other = if p.jid.is_lid() { p.phone_number } else { p.lid }; (p.jid, other, admin) }).collect(),
                    };
                    let _ = notes.send(Note::Group(jid, Box::new(g)));
                }
                Err(e) => log::warn!("A group: {e}"),
            }
        });
    }

    fn group(&mut self, jid: &str, g: Group) -> Db<()> {
        let chat = self.store.chat(jid)?;
        let mut people = vec![];
        for (jid, other, admin) in &g.people { self.learn(jid, other.as_ref())?; people.push((bare(jid), *admin)); }
        let mine = people.iter().find(|p| self.is_me(&p.0)).is_some_and(|p| p.1);
        self.store.members(chat, &people, &[self.me.pn.clone(), self.me.lid.clone()])?;
        if !g.name.is_empty() { self.store.set_text(chat, TextField::Name, &g.name)?; }
        self.store.set_text(chat, TextField::About, &g.about)?;
        self.store.set(chat, Field::Closed, g.closed.into())?;
        self.store.set(chat, Field::Admin, mine.into())?;
        self.store.set(chat, Field::Vanish, g.vanish)?;
        Ok(())
    }

    // --- older messages, which the other phone sends after linking ---

    fn history(&mut self, part: Past) -> Db<()> {
        match part {
            Past::Chat(c) => self.old_chat(&c),
            Past::Rest(r) => {
                for p in &r.phone_number_to_lid_mappings { if let (Some(l), Some(n)) = (&p.lid_jid, &p.pn_jid) { self.store.learn(&clean(l), &clean(n))?; } }
                for p in &r.pushnames { if let (Some(j), Some(n)) = (&p.id, &p.pushname) && n != "-" { self.store.named(&clean(j), "", n)?; } }
                for c in &r.inline_contacts {
                    let name = c.full_name.as_deref().or(c.first_name.as_deref()).unwrap_or("");
                    if let Some(j) = c.pn_jid.as_ref().or(c.lid_jid.as_ref()) { self.store.named(&clean(j), name, "")?; }
                }
                Ok(())
            }
            Past::End(percent) => {
                let over = percent >= 100;
                if over { self.loading = -1; self.history = None; } else { self.loading = self.loading.max(percent.into()); self.history = Some(Instant::now() + HISTORY); }
                self.status();
                Ok(())
            }
        }
    }

    fn old_chat(&mut self, c: &wa::Conversation) -> Db<()> {
        let Ok(jid) = c.id.parse::<Jid>() else { return Ok(()) };
        if !chat_like(&jid) { return Ok(()); }
        for (l, n) in [(Some(&c.id), c.pn_jid.as_ref()), (c.lid_jid.as_ref(), Some(&c.id))] { if let (Some(l), Some(n)) = (l, n) { self.store.learn(&clean(l), &clean(n))?; } }
        let chat = self.store.chat(&bare(&jid))?;
        self.store.addressed(chat, &bare(&jid))?;
        if let Some(name) = c.name.as_deref().or(c.display_name.as_deref()).filter(|n| !n.is_empty()) {
            if jid.is_group() { self.store.set_text(chat, TextField::Name, name)?; } else { self.store.named(&bare(&jid), name, "")?; }
        }
        if let Some(about) = &c.description { self.store.set_text(chat, TextField::About, about)?; }
        for (field, value) in [(Field::Archived, c.archived.map(i64::from)), (Field::Pinned, c.pinned.map(i64::from)), (Field::Vanish, c.ephemeral_expiration.map(i64::from)),
                               (Field::Closed, c.read_only.map(i64::from)), (Field::Muted, c.mute_end_time.map(|t| if t as i64 <= 0 || t > i64::MAX as u64 { -((t != 0) as i64) } else if t > 99_999_999_999 { (t / 1000) as i64 } else { t as i64 }))] {
            if let Some(value) = value { self.store.set(chat, field, value)?; }
        }
        if !c.participant.is_empty() {
            use wa::group_participant::Rank;
            let people: Vec<_> = c.participant.iter().map(|p| (clean(&p.user_jid), matches!(p.rank, Some(Rank::ADMIN | Rank::SUPERADMIN)))).collect();
            self.store.members(chat, &people, &[self.me.pn.clone(), self.me.lid.clone()])?;
        }
        for m in &c.messages { if let Some(w) = m.message.as_option() { self.old_message(chat, &jid, w)?; } }
        // What came meanwhile counts on top, but the history has the same ones again.
        let unread = c.unread_count.unwrap_or(0) as i64;
        if unread > 0 { self.store.set(chat, Field::Unread, unread)?; } else if c.marked_as_unread == Some(true) { self.store.set(chat, Field::Unread, -1)?; }
        Ok(())
    }

    fn old_message(&mut self, chat: i64, jid: &Jid, w: &wa::WebMessageInfo) -> Db<()> {
        use wa::web_message_info::Status as S;
        let mine = w.key.from_me == Some(true);
        let address = if mine { String::new() } else if jid.is_group() { clean(w.key.participant.as_deref().or(w.participant.as_deref()).unwrap_or("")) } else { bare(jid) };
        let mut n = match w.message.as_option().map(read::what) { Some(What::New(n)) => *n, _ => match read::stub(w) { Some(n) => n, None => return Ok(()) } };
        n.id = w.key.id.clone().unwrap_or_default();
        if n.id.is_empty() || (!mine && address.is_empty() && n.kind != Kind::News) { return Ok(()); }
        if let Some(name) = w.push_name.as_deref().filter(|n| !n.is_empty() && !mine) && !address.is_empty() { self.store.named(&address, "", name)?; }
        (n.sender, n.address) = (address.clone(), address);
        n.at = w.message_timestamp.unwrap_or(0) as i64;
        n.starred = w.starred == Some(true);
        n.state = if !mine { State::Received } else { match w.status { Some(S::DELIVERY_ACK) => State::Delivered, Some(S::READ | S::PLAYED) => State::Read, Some(S::ERROR) => State::Failed, _ => State::Sent } };
        if let Some(q) = &mut n.quote { let s = clean(&q.sender); q.sender = if self.is_me(&s) { String::new() } else { s }; }
        // A poll's votes need its secret, which the history keeps beside the message.
        if n.kind == Kind::Poll && let Some(s) = &w.message_secret && let Ok(mut m) = codec::message_decode(&n.proto) {
            let mut c = m.message_context_info.take().unwrap_or_default();
            c.message_secret = Some(s.clone());
            m.message_context_info = waproto::protobuf::MessageField::some(c);
            n.proto = codec::message_to_vec(&m);
        }
        let Some(id) = self.store.add(chat, &n)? else { return Ok(()) };
        for r in &w.reactions {
            let who = if r.key.from_me == Some(true) { String::new() } else { clean(r.key.participant.as_deref().or(r.key.remote_jid.as_deref()).unwrap_or("")) };
            if let Some(e) = &r.text { self.store.react(id, &who, e, r.sender_timestamp_ms.unwrap_or(0) / 1000)?; }
        }
        let answers = if w.poll_updates.is_empty() { vec![] } else { self.store.answers(id)? };
        for v in &w.poll_updates {
            let k = &v.poll_update_message_key;
            let who = if k.from_me == Some(true) { String::new() } else { clean(k.participant.as_deref().or(k.remote_jid.as_deref()).unwrap_or("")) };
            let bits = answers.iter().enumerate().filter(|(_, a)| v.vote.selected_options.contains(&a.1)).fold(0, |b, (i, _)| b | 1 << i);
            self.store.vote(id, &who, bits, v.sender_timestamp_ms.unwrap_or(0))?;
        }
        Ok(())
    }

    // --- what the screens ask for ---

    fn command(&mut self, words: &str, file: Option<std::os::fd::OwnedFd>) -> Db<()> {
        let (word, rest) = words.split_once('\n').unwrap_or((words, ""));
        let n = |i: usize| rest.split('\n').nth(i).and_then(|s| s.parse::<i64>().ok()).unwrap_or(0);
        let s = |i: usize| rest.split('\n').nth(i).unwrap_or("");
        let tail = |i: usize| rest.splitn(i + 1, '\n').nth(i).unwrap_or("").to_string();
        match word {
            "look" => self.look_now(),
            "visible" => { self.visible = n(0) != 0; self.wifi = n(1) != 0; self.lit = n(2) != 0; if !self.visible { self.open = 0; } self.presence(); self.media.visible(self.visible); if self.visible { self.status(); } }
            "link" => if self.engine.is_none() && self.link != Link::Linked {
                let number = number::whole(s(0), n(1) as u16);
                if !s(0).is_empty() && number.is_none() { self.set(Link::Unlinked, Trouble::NoLink); return Ok(()); }
                (self.code, self.typed) = (String::new(), String::new());
                self.number = number.clone().unwrap_or_default();
                self.set(Link::Linking, Trouble::Fine);
                self.start(number);
            },
            "unlink" => self.wipe(Trouble::Fine, true),
            "nolink" => if self.link == Link::Linking { self.stop(false, true); self.set(Link::Unlinked, Trouble::Fine); },
            "open" => self.front(n(0))?,
            "typing" => self.writes(n(0))?,
            "draft" => { self.store.set_text(n(0), TextField::Draft, &tail(1))?; }
            "mark" => self.mark(n(0), s(1), n(2) != 0)?,
            "clear" => if let Some(c) = self.store.about(n(0))? {
                let last = self.last(&c)?;
                for id in self.store.clear(c.id, false)? { self.media.drop(id); }
                self.todo(Job::Clear { chat: c.address, last })?;
            },
            "leave" => if let Some(c) = self.store.about(n(0))?.filter(|c| c.group) { self.todo(Job::Leave(c.jid))?; },
            "vanish" => if let Some(c) = self.store.about(n(0))? { self.store.set(c.id, Field::Vanish, n(1))?; self.todo(Job::Vanish { chat: c.jid, seconds: n(1) as u32 })?; },
            "find" => self.find(s(0), n(1) as u16),
            "info" => self.info(n(0))?,
            "send" => self.write(n(0), n(1), &tail(2))?,
            "place" => self.place(n(0), s(1), s(2))?,
            "person" => self.person(n(0), s(1), &tail(2))?,
            "pick" => self.pick(file),
            "photo" => self.photo(n(0), &tail(1))?,
            "voice" => self.voice(n(0))?,
            "retry" => { self.store.state(n(0), State::Sending)?; self.again = Instant::now(); }
            "edit" => if let Some(m) = self.store.message(n(0))?.filter(|m| m.sender.is_empty()) { self.store.edit(m.id, &tail(1))?; self.todo(Job::Edit { target: self.at(&m), text: tail(1) })?; },
            "delete" => if let Some(m) = self.store.message(n(0))? {
                self.media.drop(m.id);
                let never_left = matches!(m.state, State::Sending | State::Failed);
                if n(1) != 0 && !never_left { self.store.take_back(m.id)?; self.todo(Job::TakeBack(self.at(&m)))?; }
                else { self.store.delete(m.id)?; if !never_left { self.todo(Job::Hide(self.at(&m)))?; } }
            },
            "react" => if let Some(m) = self.store.message(n(0))? { self.store.react(m.id, "", s(1), now())?; self.todo(Job::React { target: self.at(&m), emoji: s(1).into() })?; },
            "star" => if let Some(m) = self.store.message(n(0))? { self.store.star(m.id, n(1) != 0)?; self.todo(Job::Star { target: self.at(&m), on: n(1) != 0 })?; },
            "forward" => self.forward(n(0), n(1))?,
            "vote" => if let Some(m) = self.store.message(n(0))? {
                let options = self.store.answers(m.id)?.into_iter().enumerate().filter(|(i, _)| n(1) >> i & 1 != 0).map(|(_, a)| a.0).collect();
                self.store.vote(m.id, "", n(1), now() * 1000)?;
                let mut target = self.at(&m);
                if target.sender.is_empty() { target.sender = self.me.pn.clone(); }
                self.todo(Job::Vote { target, options, secret: vec![] })?;
            },
            "choose" => { self.store.choose(n(0), n(1))?; self.again = Instant::now(); }
            "tidy" => { let unsent = self.store.unsent()?; self.media.tidy(&unsent); self.store.files_gone()?; self.status(); }
            _ => self.media_command(word, rest)?,
        }
        Ok(())
    }

    fn at(&self, m: &Message) -> Ref {
        let chat = self.store.about(m.chat).ok().flatten().unwrap_or_default();
        Ref { chat: chat.address, id: m.wid.clone(), sender: m.address.clone(), mine: m.sender.is_empty(), at: m.at }
    }
    fn last(&self, c: &Chat) -> Db<Option<Ref>> { Ok(self.store.last(c.id)?.map(|m| self.at(&m))) }
    fn todo(&mut self, job: Job) -> Db<()> { self.again = Instant::now(); self.store.todo(&job.words()) }

    fn front(&mut self, chat: i64) -> Db<()> {
        self.open = chat;
        let Some(c) = self.store.about(chat)? else { return Ok(()) };
        let marked = c.unread < 0;
        let unread = self.store.read(chat)?;
        self.say_read(chat, unread)?;
        if marked { let last = self.last(&c)?; self.todo(Job::Mark { chat: c.address.clone(), what: "unread".into(), on: false, last })?; }
        if c.group { if self.store.member_count(chat)? == 0 { self.ask_group(&c.jid); } }
        else if let (Some(client), Ok(jid)) = (self.client().cloned(), c.address.parse::<Jid>()) {
            // Or WhatsApp doesn't say when this person writes.
            tokio::spawn(async move { let _ = client.presence().subscribe(jid).await; });
        }
        for id in self.store.missing(chat, 30)? { if let Some(m) = self.store.message(id)? { self.load(id, m.kind, 0, 0); } }
        Ok(())
    }

    fn say_read(&mut self, chat: i64, mut list: Vec<(String, String)>) -> Db<()> {
        let Some(c) = self.store.about(chat)? else { return Ok(()) };
        let visible = self.choice(RECEIPTS) != 0;
        if c.group { list.sort(); }
        for part in list.chunk_by(|a, b| !c.group || a.0 == b.0) {
            let sender = if c.group { part[0].0.clone() } else { String::new() };
            self.todo(Job::Read { chat: c.address.clone(), sender, visible, ids: part.iter().map(|p| p.1.clone()).collect() })?;
        }
        Ok(())
    }

    fn writes(&mut self, chat: i64) -> Db<()> {
        if self.told.is_some_and(|t| t.elapsed() < Duration::from_secs(10)) { return Ok(()); }
        self.told = Some(Instant::now());
        if let (Some(c), Some(client)) = (self.store.about(chat)?, self.client().cloned()) && let Ok(jid) = c.address.parse::<Jid>() {
            tokio::spawn(async move { let _ = client.chatstate().send_composing(&jid).await; });
        }
        Ok(())
    }

    fn mark(&mut self, chat: i64, what: &str, on: bool) -> Db<()> {
        let Some(c) = self.store.about(chat)? else { return Ok(()) };
        let last = self.last(&c)?;
        let (field, value) = match what {
            "archive" => (Field::Archived, on.into()), "pin" => (Field::Pinned, if on { now() } else { 0 }), "mute" => (Field::Muted, -i64::from(on)),
            "unread" => (Field::Unread, -i64::from(on)), "block" => (Field::Blocked, on.into()), _ => return Ok(()),
        };
        self.store.set(chat, field, value)?;
        self.todo(Job::Mark { chat: c.address, what: what.into(), on, last })
    }

    fn find(&mut self, written: &str, mcc: u16) {
        let Some(number) = number::whole(written, mcc) else { self.shell.say("found\n3\n0"); return };
        let jid = format!("{number}@s.whatsapp.net");
        // Somebody that one has a chat with is surely there.
        if let Ok(Some(chat)) = self.store.find(&jid) { self.shell.say(&format!("found\n2\n{chat}")); return; }
        let (Some(client), Ok(asked)) = (self.client().cloned(), jid.parse::<Jid>()) else { self.shell.say("found\n4\n0"); return };
        let notes = self.notes.clone();
        tokio::spawn(async move {
            let answer = tokio::time::timeout(Duration::from_secs(20), client.contacts().is_on_whatsapp(&[asked])).await;
            let note = match answer {
                Ok(Ok(list)) => Note::Found(list.into_iter().find(|r| r.is_registered).map(|r| (if r.jid.is_pn() { bare(&r.jid) } else { r.pn_jid.as_ref().map(bare).unwrap_or(jid) },
                    r.lid.as_ref().map(bare).unwrap_or_default())), true),
                _ => Note::Found(None, false),
            };
            let _ = notes.send(note);
        });
    }

    fn found(&mut self, found: Option<(String, String)>, answered: bool) -> Db<()> {
        let Some((jid, lid)) = found else { self.shell.say(if answered { "found\n3\n0" } else { "found\n4\n0" }); return Ok(()) };
        self.store.learn(&lid, &jid)?;
        let chat = self.store.chat(&jid)?;
        // The screens look it up at once.
        self.store.commit()?;
        self.shell.say(&format!("found\n2\n{chat}"));
        self.store.begin()
    }

    fn info(&mut self, chat: i64) -> Db<()> {
        let Some(c) = self.store.about(chat)? else { return Ok(()) };
        if c.group { self.groups.remove(&c.jid); self.ask_group(&c.jid); return Ok(()); }
        let (Some(client), Ok(jid)) = (self.client().cloned(), c.address.parse::<Jid>()) else { return Ok(()) };
        let notes = self.notes.clone();
        tokio::spawn(async move {
            if let Ok(all) = client.contacts().get_user_info(&[jid]).await && let Some(about) = all.into_values().find_map(|i| i.status) { let _ = notes.send(Note::About(chat, about)); }
        });
        Ok(())
    }

    // --- sending ---

    fn new_id(&self) -> String { wacore::request::RequestUtils::typed_message_id_at(self.me.pn.parse::<Jid>().ok().as_ref(), now() as u64).as_str().to_string() }

    pub fn put(&mut self, chat: i64, mut n: New, answers: i64) -> Db<Option<i64>> {
        (n.id, n.at, n.state) = (self.new_id(), now(), State::Sending);
        if answers != 0 && let Some(q) = self.store.message(answers)? {
            n.quote = Some(crate::store::Quote { id: q.wid, sender: q.sender, kind: q.kind, text: if q.kind == Kind::File { q.name } else { q.text.chars().take(200).collect() } });
        }
        self.again = Instant::now();
        self.told = None;
        let id = self.store.add(chat, &n)?;
        // Writing to an archived chat brings it back, as on the other phone.
        if self.store.set(chat, Field::Archived, 0)? { self.mark(chat, "archive", false)?; }
        Ok(id)
    }

    fn write(&mut self, chat: i64, answers: i64, text: &str) -> Db<()> {
        if text.trim().is_empty() { return Ok(()); }
        self.store.set_text(chat, TextField::Draft, "")?;
        self.put(chat, New { text: text.trim_end().into(), ..New::default() }, answers).map(|_| ())
    }

    fn place(&mut self, chat: i64, latitude: &str, longitude: &str) -> Db<()> {
        let (Ok(a), Ok(b)) = (latitude.parse::<f64>(), longitude.parse::<f64>()) else { return Ok(()) };
        let mut l = wa::message::LocationMessage::default();
        (l.degrees_latitude, l.degrees_longitude) = (Some(a), Some(b));
        let mut m = wa::Message::default();
        m.location_message = waproto::protobuf::MessageField::some(l);
        self.put(chat, New { kind: Kind::Place, place: (a, b), proto: codec::message_to_vec(&m), ..New::default() }, 0).map(|_| ())
    }

    fn person(&mut self, chat: i64, number: &str, name: &str) -> Db<()> {
        let digits: String = number.chars().filter(char::is_ascii_digit).collect();
        let name = name.replace(['\n', '\r'], " ");
        let mut c = wa::message::ContactMessage::default();
        c.display_name = Some(name.clone());
        c.vcard = Some(format!("BEGIN:VCARD\nVERSION:3.0\nN:;{name};;;\nFN:{name}\nTEL;type=CELL;waid={digits}:{number}\nEND:VCARD"));
        let mut m = wa::Message::default();
        m.contact_message = waproto::protobuf::MessageField::some(c);
        self.put(chat, New { kind: Kind::Person, text: name, name: number.into(), proto: codec::message_to_vec(&m), ..New::default() }, 0).map(|_| ())
    }

    fn forward(&mut self, id: i64, chat: i64) -> Db<()> {
        let Some(m) = self.store.message(id)? else { return Ok(()) };
        let Some(whole) = self.body(&m) else { return Ok(()) };
        let copy = whole.prepare_for_forward();
        let Some(mut n) = read::read(&copy) else { return Ok(()) };
        n.forwarded = true;
        n.proto = codec::message_to_vec(&copy);
        n.options = vec![];
        if let Some(new) = self.put(chat, n, 0)? && self.media.copy(id, new) { self.store.file(new, File::Here)?; }
        Ok(())
    }

    /// The message itself, made again from the records.
    fn body(&self, m: &Message) -> Option<wa::Message> {
        if !m.proto.is_empty() { return codec::message_decode(&m.proto).ok(); }
        if m.kind != Kind::Words { return None; }
        let mut w = wa::Message::default();
        w.conversation = Some(m.text.clone());
        Some(w)
    }

    /// One job after the other, and only while WhatsApp listens.
    fn keep_up(&mut self) {
        let now = Instant::now();
        let over: Vec<i64> = self.typing.iter().filter(|(_, t)| t.1 <= now).map(|(c, _)| *c).collect();
        for chat in over { self.typing_over(chat); }
        self.media.tick(&mut self.shell);
        self.line(now);
        if self.history.is_some_and(|t| t <= now) { self.history = None; self.loading = -1; self.status(); }
        if self.again > now || self.link != Link::Linked { return; }
        if self.engine.is_none() && self.online == Online::Offline { self.start(None); return; }
        let Some(client) = self.client().cloned() else { return };
        if let Err(e) = self.hand_on(&client).and_then(|_| self.loads()) { log::error!("{e}"); }
        self.changed();
    }

    fn hand_on(&mut self, client: &Arc<Client>) -> Db<()> {
        let waiting = self.store.waiting()?;
        for m in &waiting {
            if self.sending == Some(m.id) || self.uploading.contains(&m.id) || self.unacknowledged.values().any(|i| *i == m.id) { continue; }
            if m.kind.has_file() && !self.has_address(m) {
                if self.uploading.is_empty() { self.uploading.insert(m.id); self.upload(client, m); }
                continue;
            }
            if self.sending.is_some() { continue; }
            let Some(mut body) = self.body(m) else { self.failed(m.id)?; continue };
            if let Some(q) = &m.quote && let Some(q) = self.target(m.chat, q)? && let Some(quoted) = self.body(&q) {
                let sender = if q.sender.is_empty() { if is_lid(&q.jid) { self.me.lid.clone() } else { self.me.pn.clone() } } else { q.address.clone() };
                net::answer(&mut body, &q.wid, &sender, &quoted);
            }
            let Some(c) = self.store.about(m.chat)? else { continue };
            self.sending = Some(m.id);
            self.pace.talks(Instant::now());
            self.unacknowledged.insert(m.wid.clone(), m.id);
            let (client, notes, id, wid) = (client.clone(), self.notes.clone(), m.id, m.wid.clone());
            tokio::spawn(async move { let r = net::send(&client, &c.jid, &wid, body, c.vanish as u32).await; let _ = notes.send(Note::Sent(id, r.map_err(|e| e.to_string()))); });
        }
        if self.doing.is_none() && let Some((id, words, tries)) = self.store.next_todo()? {
            let job = match Job::from(&words) {
                Some(Job::Vote { target, options, .. }) => match self.store.find(&target.chat)?.map(|c| self.target(c, &target.id)).transpose()?.flatten().and_then(|m| secret(&m.proto)) {
                    Some(secret) => Some(Job::Vote { target, options, secret }), None => None,
                },
                job => job,
            };
            let Some(job) = job.filter(|_| tries < 4) else { return self.store.done(id) };
            self.doing = Some(id);
            let (client, notes) = (client.clone(), self.notes.clone());
            tokio::spawn(async move {
                let r = tokio::time::timeout(Duration::from_secs(60), job.run(&client)).await.map_err(|_| "no answer".to_string()).and_then(|r| r.map_err(|e| e.to_string()));
                let _ = notes.send(Note::Did(id, r));
            });
        }
        Ok(())
    }

    fn sent(&mut self, id: i64, result: Result<(), String>) -> Db<()> {
        if self.sending == Some(id) { self.sending = None; }
        if let Err(e) = result {
            log::warn!("Not sent: {e}");
            self.unacknowledged.retain(|_, i| *i != id);
            // Without a network it just waits. Otherwise trying again wouldn't help.
            if self.online == Online::Online && self.engine.as_ref().is_some_and(|e| e.client.is_logged_in()) { self.failed(id)?; }
        }
        Ok(())
    }
    fn failed(&mut self, id: i64) -> Db<()> {
        if self.store.state(id, State::Failed)? && let Some(m) = self.store.message(id)? { self.shell.say(&format!("event\n1\n{}\n{id}", m.chat)); }
        Ok(())
    }
    fn did(&mut self, id: i64, result: Result<(), String>) -> Db<()> {
        if self.doing == Some(id) { self.doing = None; }
        match result {
            Ok(()) => self.store.done(id),
            Err(e) => { log::warn!("Not done: {e}"); self.again = Instant::now() + Duration::from_secs(5); if self.online == Online::Online { self.store.tried(id) } else { Ok(()) } }
        }
    }

    // --- the connection ---

    fn presence(&mut self) {
        let Some(client) = self.client().cloned() else { return };
        // Others see "online" only while the owner looks at the chats. And the
        // other phone rings again as soon as nobody does.
        let here = self.visible;
        tokio::spawn(async move { let _ = if here { client.presence().set_available().await } else { client.presence().set_unavailable().await }; });
    }

    fn next_look(&self) -> Instant {
        let far = Instant::now() + Duration::from_secs(3600);
        let mut t = far;
        if self.link == Link::Linked {
            if let Some(n) = self.pace.next(Instant::now()) { t = t.min(n); }
            if self.again > Instant::now() { t = t.min(self.again); }
        }
        if let Some(first) = self.typing.values().map(|t| t.1).min() { t = t.min(first); }
        if let Some(h) = self.history { t = t.min(h); }
        t.max(Instant::now() + Duration::from_millis(5))
    }

    /// The phone was woken for it.
    fn look_now(&mut self) {
        self.pace.look(Instant::now());
        // What was open before it slept is dead by now, and the next try may be far away.
        if self.online == Online::Connecting && !self.paused && let Some(e) = &self.engine { let c = e.client.clone(); tokio::spawn(async move { c.reconnect_immediately().await }); }
    }

    /// Goes online and off again, and tells the shell whether the phone may sleep.
    fn line(&mut self, now: Instant) {
        let busy = self.visible || self.loading >= 0 || self.sending.is_some() || self.doing.is_some() || !self.uploading.is_empty() || self.media.busy();
        let facts = pace::Now { stay: self.choice(STAY), busy, sounds: self.media.sounds(), lit: self.lit, online: self.online == Online::Online };
        let mut plan = self.pace.plan(now, facts);
        // While it's being linked the other phone is in the hand, and this one goes dark.
        if self.link != Link::Linked { plan = pace::Plan { on: true, awake: facts.sounds || self.link == Link::Linking, wakes: false }; }
        if let Some(e) = &self.engine && plan.on == self.paused {
            self.paused = !plan.on;
            self.online = if plan.on { Online::Connecting } else { Online::Offline };
            if plan.on { e.client.resume(); } else { let client = e.client.clone(); tokio::spawn(async move { client.pause().await; }); }
            self.status();
        }
        if self.rest != (plan.awake, plan.wakes) {
            self.rest = (plan.awake, plan.wakes);
            self.shell.say(&format!("awake\n{}\n{}", plan.awake as u8, if plan.wakes { pace::EVERY.as_secs() } else { 0 }));
        }
    }
}

fn secret(proto: &[u8]) -> Option<Vec<u8>> { codec::message_decode(proto).ok()?.message_context_info.message_secret.clone().filter(|s| !s.is_empty()) }

/// Reads the history beside the rest, one chat after the other.
fn unpack(h: &LazyHistorySync, past: &mpsc::Sender<Past>) -> Result<(), String> {
    let mut s = h.stream();
    while let Some(c) = s.next_conversation().map_err(|e| e.to_string())? {
        if past.blocking_send(Past::Chat(Box::new(c))).is_err() { return Ok(()); }
    }
    let rest = s.remainder().map_err(|e| e.to_string())?;
    let _ = past.blocking_send(Past::Rest(Box::new(rest)));
    if let Some(p) = h.progress() { let _ = past.blocking_send(Past::End(p as i32)); }
    Ok(())
}

#[cfg(test)]
#[path = "app-test.rs"]
mod tests;
