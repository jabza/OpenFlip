//! Signal, with an account of this phone's own. No other phone or computer is needed.
//!
//! The library knows how Signal's servers are spoken to and how messages are sealed.
//! What is here keeps the connection, and turns what comes and goes into the words that
//! the rest of the service shares with Telegram. It has a thread of its own, since the
//! library can't move between threads and sealing takes its time on a small processor.
mod call;
mod files;
mod groups;
mod hear;
mod join;
mod keys;
mod line;
mod people;
mod tell;

use crate::net::{Ask, Online, Said, Step, Trouble, Voice};
use futures::FutureExt;
use keys::Keys;
use libsignal_service::configuration::{ServiceCredentials, SignalServers};
use libsignal_service::protocol::{Aci, Pni, ServiceId};
use libsignal_service::session_lock::SessionLock;
use serde::{Deserialize, Serialize};
use std::cell::{Cell, RefCell};
use std::collections::{HashMap, HashSet, VecDeque};
use std::path::PathBuf;
use std::rc::Rc;
use tokio::sync::{Notify, mpsc};
use tokio::task::spawn_local;
use uuid::Uuid;

/// The owner's account. Whoever knows this is the owner, as far as Signal goes.
#[derive(Clone, Serialize, Deserialize)]
struct Me { aci: Uuid, pni: Uuid, number: String, password: String, profile: [u8; 32], name: String, lock: Option<String> }
impl Me {
    fn aci(&self) -> Aci { Aci::from_uuid_bytes(*self.aci.as_bytes()) }
    fn pni(&self) -> Pni { Pni::from_uuid_bytes(*self.pni.as_bytes()) }
    fn credentials(&self) -> Option<ServiceCredentials> {
        Some(ServiceCredentials { aci: Some(self.aci), pni: Some(self.pni), phonenumber: self.number.parse().ok()?, password: Some(self.password.clone()), device_id: None })
    }
}

type Order = Rc<tokio::sync::Mutex<()>>;

struct Signal {
    keys: Keys, numbers: Keys, // for what comes to the account, and for what comes to its number
    voice: Voice,
    lock: SessionLock,
    me: RefCell<Option<Rc<Me>>>,
    line: RefCell<Option<Rc<line::Line>>>,
    want: Cell<bool>, nudge: Notify,
    last: Cell<u64>,                                     // The newest time that a message was given
    room: std::sync::Arc<tokio::sync::Semaphore>,                    // for messages that the chats don't have yet
    order: RefCell<HashMap<String, Order>>,              // One message after the other in each chat
    reached: RefCell<HashMap<String, HashSet<String>>>,  // who has a message already that isn't with everybody yet
    asked: RefCell<VecDeque<String>>, ask: Notify,       // Whose names to look up
    receipts: RefCell<HashMap<String, Vec<u64>>>,
    met: RefCell<HashSet<String>>,
    resets: RefCell<VecDeque<i64>>,
    puzzle: RefCell<Option<(String, String)>>,           // To whom a message only goes once it is solved, and what Signal calls it
    solved_at: Cell<Option<std::time::Instant>>,
    files: tokio::sync::Semaphore,                       // One at a time is in memory
}

/// Signal's own. A build for tests can be told of another, by a file that names it.
#[cfg(not(debug_assertions))]
fn servers() -> SignalServers { SignalServers::Production }
#[cfg(debug_assertions)]
fn servers() -> SignalServers {
    use libsignal_service::configuration::{STAGING, ServiceConfiguration};
    let Some(file) = std::env::var_os("OPENFLIP_SIGNAL_TEST") else { return SignalServers::Production };
    STAGING.get_or_init(|| {
        let all: serde_json::Value = serde_json::from_slice(&std::fs::read(file).expect("the test's file")).expect("the test's words");
        let word = |k: &str| all[k].as_str().expect("a word").to_string();
        let bytes = |k: &str| base64::Engine::decode(&base64::engine::general_purpose::STANDARD, word(k)).expect("base64");
        let url = || word("url").parse().expect("an address");
        ServiceConfiguration {
            service_url: url(), grpc_url: url(), storage_url: url(), cdn_urls: [0, 2, 3].map(|n| (n, url())).into(), certificate_authorities: vec![word("ca")],
            unidentified_sender_trust_roots: vec![libsignal_service::protocol::PublicKey::deserialize(&bytes("trust")).expect("a key")],
            zkgroup_server_public_params: libsignal_service::zkgroup::deserialize(&bytes("zk")).expect("keys"),
        }
    });
    SignalServers::Staging
}

fn key(id: &ServiceId) -> String { format!("s:{}", id.service_id_string()) }
fn whom(key: &str) -> Option<ServiceId> { ServiceId::parse_from_service_id_string(key.strip_prefix("s:")?) }
fn master(key: &str) -> Option<[u8; 32]> { hex::decode(key.strip_prefix("g:")?).ok()?.try_into().ok() }
/// A name in the records is the time it was sent, and a number if it's one of several parts.
fn time(wid: &str) -> u64 { wid.split('/').next().and_then(|t| t.parse().ok()).unwrap_or(0) }

pub fn start(dir: PathBuf, voice: Voice) -> mpsc::UnboundedSender<Ask> {
    let (ask, asked) = mpsc::unbounded_channel();
    let end = voice.clone();
    let started = std::thread::Builder::new().name("signal".into()).spawn(move || {
        let end = voice.clone();
        match tokio::runtime::Builder::new_current_thread().enable_all().max_blocking_threads(4).build() {
            Ok(runtime) => {
                let all = tokio::task::LocalSet::new();
                if let Err(e) = all.block_on(&runtime, run(dir, voice, asked)) { log::error!("Signal: {e}"); }
                drop(all);
                runtime.shutdown_timeout(std::time::Duration::from_secs(1));
            }
            Err(e) => log::error!("Signal: {e}"),
        }
        end.say(Said::Stopped);
    });
    if let Err(e) = started { log::error!("Signal: {e}"); end.say(Said::Stopped); }
    ask
}

async fn run(dir: PathBuf, voice: Voice, mut asked: mpsc::UnboundedReceiver<Ask>) -> rusqlite::Result<()> {
    let s = Rc::new(Signal::open(Keys::open(&dir.join("session.db"))?, voice)?);
    if let Some(me) = s.me() { s.voice.say(s.joined(&me)); }
    let (left, line) = (s.clone(), s.clone());
    spawn_local(async move { left.left_over().await; line.keep().await; });
    spawn_local(s.clone().look_up_names());
    let mut joining: Option<(mpsc::UnboundedSender<join::Typed>, tokio::task::JoinHandle<()>)> = None;
    while let Some(ask) = asked.recv().await {
        let s = s.clone();
        match ask {
            Ask::Join(number) => {
                let (to, typed) = mpsc::unbounded_channel();
                if let Some((_, old)) = joining.replace((to, spawn_local(join::join(s, number, typed)))) { old.abort(); }
            }
            Ask::Answer(step, words) => match &joining {
                Some((to, _)) => { let _ = to.send(join::Typed::Answer(step, words)); }
                None if step == Step::Human => { spawn_local(async move { s.solved(&words).await }); }
                None => {}
            },
            Ask::OtherWay => if let Some((to, _)) = &joining { let _ = to.send(join::Typed::OtherWay); },
            Ask::Leave => {
                if let Some((_, task)) = joining.take() { task.abort(); }
                s.leave().await;
                drop(s);
                return std::fs::remove_dir_all(&dir).or_else(|e| { log::error!("{e}"); Ok(()) });
            }
            Ask::Quit => break,
            Ask::Online { on, .. } => { s.want.set(on); s.nudge.notify_one(); }
            Ask::Look => { spawn_local(async move { s.still_there().await }); }
            Ask::Writes(chat) => { spawn_local(async move { s.writes(&chat).await; }); }
            // One after the other in a chat. A large film doesn't hold up the other chats.
            Ask::Send(out) => { let turn = s.turn(&out.chat); spawn_local(async move { let _mine = turn.lock().await; s.send(*out).await }); }
            Ask::Do(id, job) => { let turn = s.turn(job.chat()); spawn_local(async move { let _mine = turn.lock().await; let done = s.work(job).await; s.voice.say(Said::Did(id, done)); }); }
            Ask::Fetch { id, source, small, to, most, .. } => { spawn_local(async move { let got = s.fetch(&source, &to, most).await; s.voice.say(Said::Loaded { id, small, got }); }); }
            Ask::Find(number) => { spawn_local(async move { let found = s.find(&number).await; s.voice.say(Said::Found(found)); }); }
            Ask::Group { name, numbers } => { spawn_local(async move { let made = s.make_group(&name, &numbers).await; s.voice.say(Said::Found(made)); }); }
            Ask::Open(chat) | Ask::About(chat) => { spawn_local(async move { s.about(&chat).await }); }
            Ask::Here(_) | Ask::Close(_) | Ask::Older { .. } | Ask::Check { .. } | Ask::Films(..) | Ask::Film { .. } => {}
            Ask::Call(c) => { spawn_local(async move { s.call(c).await }); }
        }
    }
    Ok(())
}

impl Signal {
    fn open(keys: Keys, voice: Voice) -> rusqlite::Result<Signal> {
        let me = keys.fact::<String>("me")?.and_then(|w| serde_json::from_str(&w).ok()).map(Rc::new);
        Ok(Signal {
            numbers: keys.of_number(), keys, voice, lock: SessionLock::default(), me: RefCell::new(me), line: RefCell::new(None), want: Cell::new(false), nudge: Notify::new(), last: Cell::new(0),
            room: std::sync::Arc::new(tokio::sync::Semaphore::new(line::AT_ONCE)), order: RefCell::default(), reached: RefCell::default(), asked: RefCell::default(), ask: Notify::new(), receipts: RefCell::default(),
            met: RefCell::default(), resets: RefCell::default(), puzzle: RefCell::default(), solved_at: Cell::default(), files: tokio::sync::Semaphore::new(1),
        })
    }
    fn me(&self) -> Option<Rc<Me>> { self.me.borrow().clone() }
    fn set_me(&self, me: Option<Me>) -> rusqlite::Result<()> {
        if let Some(me) = &me { self.keys.set("me", &serde_json::to_string(me).unwrap_or_default())?; }
        *self.me.borrow_mut() = me.map(Rc::new);
        Ok(())
    }
    fn joined(&self, me: &Me) -> Said { Said::In { key: key(&me.aci().into()), name: me.name.clone(), number: me.number.clone() } }
    fn is_me(&self, who: &str) -> bool { self.me().is_some_and(|m| who == key(&m.aci().into()) || who == key(&m.pni().into())) }
    /// As the records name somebody. The owner is nobody there.
    fn named(&self, who: &ServiceId) -> String { let k = key(who); if self.is_me(&k) { String::new() } else { k } }
    fn line(&self) -> Option<Rc<line::Line>> { self.line.borrow().clone() }

    fn turn(&self, chat: &str) -> Order {
        let mut all = self.order.borrow_mut();
        if all.len() > 64 { all.retain(|_, o| Rc::strong_count(o) > 1); }
        all.entry(chat.into()).or_default().clone()
    }

    /// A time of its own for each thing that leaves. It's the name that the others know it by.
    fn stamp(&self) -> u64 { let t = (crate::app::now_ms() as u64).max(self.last.get() + 1); self.last.set(t); t }

    /// The account is somebody else's now, or gone.
    fn over(&self, trouble: Trouble) {
        *self.me.borrow_mut() = None;
        if let Err(e) = self.keys.forget() { log::error!("{e}"); }
        self.voice.say(Said::Out(trouble));
    }

    /// Without a phone to get them, messages to the owner would wait at Signal unread. So the account goes too.
    async fn leave(&self) {
        let (me, line) = (self.me(), self.line());
        self.want.set(false);
        if me.is_some() && let Some(line) = line {
            let gone = tokio::time::timeout(std::time::Duration::from_secs(5), line.id().unregister_account()).await;
            if !matches!(gone, Ok(Ok(()))) { log::warn!("Signal still has the account"); }
        }
        *self.line.borrow_mut() = None;
        *self.me.borrow_mut() = None;
        if let Err(e) = self.keys.forget() { log::error!("{e}"); }
    }

    fn online(&self, online: Online) { self.voice.say(Said::Online(online)); }
}

/// A step of a session in one go. The records don't wait, so neither does this, and nothing else
/// can write between its beginning and its end.
fn at_once<T>(step: impl Future<Output = T>) -> Option<T> { tokio::task::unconstrained(step).now_or_never() }

#[cfg(test)]
#[path = "signal-test.rs"]
mod tests;
