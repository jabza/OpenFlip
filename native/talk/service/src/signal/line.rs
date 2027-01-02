//! The connection to Signal: what it brings is opened, written down and given to the chats,
//! and only then does Signal forget it. So nothing is lost when the phone goes off in between.
use super::{Me, Signal, at_once, hear::Head, join, key, servers, whom};
use crate::net::{Online, Said, Trouble};
use crate::store::State;
use futures::StreamExt;
use libsignal_service::cipher::ServiceCipher;
use libsignal_service::configuration::ServiceConfiguration;
use libsignal_service::content::ContentBody;
use libsignal_service::groups_v2::{GroupsManager, InMemoryCredentialsCache};
use libsignal_service::messagepipe::{AckHandle, Incoming, MessagePipe};
use libsignal_service::proto::{Content, Envelope, NullMessage, envelope::Type};
use libsignal_service::protocol::{
    CiphertextMessageType, DecryptionErrorMessage, DeviceId, IdentityKeyStore, PlaintextContent, SenderCertificate, ServiceId, ServiceIdKind, SessionStore, SignalProtocolError, Timestamp,
    sealed_sender_decrypt_to_usmc,
};
use libsignal_service::push_service::{DEFAULT_DEVICE_ID, PushService, ServiceError, ServiceIds};
use libsignal_service::sender::{MessageSender, OutgoingPushMessage, OutgoingPushMessages};
use libsignal_service::session_store::SessionStoreExt;
use libsignal_service::websocket::{Identified, SignalWebSocket, Unidentified};
use libsignal_service::zkgroup::profiles::ProfileKey;
use libsignal_service::{AccountManager, ServiceIdExt, USER_AGENT};
use base64::Engine;
use prost::Message;
use std::cell::{Cell, RefCell};
use std::rc::Rc;
use std::time::Duration;
use tokio::sync::oneshot;
use tokio::task::spawn_local;
use tokio::time::{Instant, sleep, timeout};

pub const AT_ONCE: usize = 64;             // Signal stops at 256 that it has no answer for
const CONNECT: Duration = Duration::from_secs(30);
const SLOWEST: u64 = 300;                  // seconds between two tries
const QUIET: Duration = Duration::from_secs(50);
const DAY: i64 = 24 * 3600;
const KEPT: i64 = 3 * DAY;                 // what left, in case somebody couldn't read it
const WAIT: i64 = 10 * 60;                 // for a message that was asked for once more
const RESETS: usize = 10;                  // in an hour

pub type Groups = GroupsManager<InMemoryCredentialsCache>;

pub struct Line {
    id: SignalWebSocket<Identified>,
    pub push: PushService,
    // The one without a name on it. Messages leave there, so that Signal doesn't see who writes.
    open: tokio::sync::Mutex<Option<SignalWebSocket<Unidentified>>>, used: Cell<Instant>,
    pass: RefCell<Option<(SenderCertificate, u64)>>,
    pub groups: tokio::sync::Mutex<Option<Groups>>,
    pub lost: RefCell<std::collections::HashSet<String>>, // groups that wouldn't load
}
impl Line {
    pub fn id(&self) -> SignalWebSocket<Identified> { self.id.clone() }
    pub async fn open(self: &Rc<Self>) -> Result<SignalWebSocket<Unidentified>, ServiceError> {
        let mut open = self.open.lock().await;
        self.used.set(Instant::now());
        if let Some(ws) = open.as_ref().filter(|w| !w.is_closed()) { return Ok(ws.clone()); }
        let mut push = PushService::new(servers(), None, USER_AGENT);
        let ws = timeout(CONNECT, push.ws("/v1/websocket/", "/v1/keepalive", &[], None)).await.unwrap_or(Err(ServiceError::Timeout { reason: "no answer" }))?;
        *open = Some(ws.clone());
        // Each connection costs battery, so this one doesn't stay.
        let line = Rc::downgrade(self);
        spawn_local(async move {
            loop {
                sleep(QUIET).await;
                let Some(line) = line.upgrade() else { return };
                if line.used.get().elapsed() < QUIET { continue; }
                *line.open.lock().await = None;
                *line.groups.lock().await = None;
                return;
            }
        });
        Ok(ws)
    }
}

/// What a broken connection says about the account
enum End { Again, Gone, Old }
fn end_of(e: &ServiceError) -> End {
    use reqwest_websocket::{Error, HandshakeError};
    let code = match e {
        ServiceError::WsError(e) => match &**e { Error::Handshake(HandshakeError::UnexpectedStatusCode(c)) => c.as_u16(), _ => 0 },
        ServiceError::UnhandledResponseCode { status, .. } => status.as_u16(),
        ServiceError::Unauthorized => 401,
        ServiceError::DeprecatedVersion => 499,
        _ => 0,
    };
    match code { 401 | 403 => End::Gone, 499 => End::Old, _ => End::Again }
}

enum Opened { Nothing, Content(i64), Before, Broken(Option<(ServiceId, DeviceId)>) }

impl Signal {
    /// Keeps a connection as long as one is wanted.
    pub async fn keep(self: Rc<Self>) {
        let mut wait = 1;
        loop {
            let Some(me) = self.me().filter(|_| self.want.get()) else { self.nudge.notified().await; continue };
            self.online(Online::Connecting);
            let begun = Instant::now();
            match timeout(CONNECT, self.connect(&me)).await.unwrap_or(Err(ServiceError::Timeout { reason: "no answer" })) {
                Ok(line) => {
                    let line = Rc::new(line);
                    *self.line.borrow_mut() = Some(line.clone());
                    self.online(Online::Online);
                    let unwanted = async { while self.want.get() && self.line().is_some_and(|l| Rc::ptr_eq(&l, &line)) { self.nudge.notified().await; } };
                    tokio::select! { _ = self.listen(&line) => {} _ = unwanted => {} }
                    *self.line.borrow_mut() = None;
                    self.online(if self.want.get() && self.me().is_some() { Online::Connecting } else { Online::Offline });
                    if begun.elapsed() > Duration::from_secs(60) { wait = 1; }
                }
                Err(e) => match end_of(&e) {
                    // Another phone has the number now.
                    End::Gone => { self.over(Trouble::Ended); continue; }
                    End::Old => { self.online(Online::Offline); self.voice.say(Said::Trouble(Trouble::Outdated)); wait = SLOWEST; }
                    End::Again => { log::info!("Signal: {}", join::plain(&e)); self.online(Online::Connecting); }
                },
            }
            tokio::select! { _ = sleep(Duration::from_secs(wait)) => wait = (wait * 2).min(SLOWEST), _ = self.nudge.notified() => wait = wait.min(2) }
        }
    }

    async fn connect(&self, me: &Me) -> Result<Line, ServiceError> {
        let credentials = me.credentials().ok_or(ServiceError::InvalidPhoneNumber)?;
        let mut push = PushService::new(servers(), Some(credentials.clone()), USER_AGENT);
        let id = push.ws("/v1/websocket/", "/v1/keepalive", &[("X-Signal-Receive-Stories", "false")], Some(credentials)).await?;
        Ok(Line { id, push, open: Default::default(), used: Cell::new(Instant::now()), pass: RefCell::new(None), groups: Default::default(), lost: Default::default() })
    }

    /// The phone slept, or its network changed. A dead connection doesn't say so by itself.
    pub async fn still_there(&self) {
        let Some(line) = self.line() else { self.nudge.notify_one(); return };
        let ping = libsignal_service::proto::WebSocketRequestMessage::new(reqwest::Method::GET).path("/v1/keepalive").build();
        let mut ws = line.id();
        if matches!(timeout(Duration::from_secs(6), ws.request(ping)).await, Ok(Ok(_))) { return self.voice.say(Said::There); }
        if self.line().is_some_and(|l| Rc::ptr_eq(&l, &line)) { *self.line.borrow_mut() = None; }
        self.nudge.notify_one();
    }

    async fn listen(self: &Rc<Self>, line: &Rc<Line>) -> Result<(), ServiceError> {
        let mut pipe = Box::pin(MessagePipe::from_socket(line.id()).stream());
        let mut upkeep: Option<tokio::task::JoinHandle<()>> = None;
        let result = loop {
            match pipe.next().await {
                Some(Ok(Incoming::Envelope { envelope, ack })) => self.envelope(envelope, ack).await,
                Some(Ok(Incoming::QueueEmpty)) => {
                    let _ = self.kept().await;
                    self.voice.say(Said::CaughtUp);
                    if upkeep.is_none() { let (s, line) = (self.clone(), line.clone()); upkeep = Some(spawn_local(async move { if let Err(e) = s.upkeep(&line).await { log::warn!("Signal's upkeep: {}", join::plain(&e)); } })); }
                }
                Some(Err(e)) => { log::info!("Signal: {}", join::plain(&e)); if matches!(e, ServiceError::WsError(_) | ServiceError::WsClosing { .. }) { break Err(e); } }
                None => break Ok(()),
            }
        };
        if let Some(u) = upkeep { u.abort(); }
        result
    }

    /// Whether the chats have all that was said so far
    fn kept(&self) -> impl Future<Output = bool> + use<> {
        let (done, kept) = oneshot::channel();
        self.voice.say(Said::Kept(done));
        async move { kept.await.unwrap_or(false) }
    }

    fn cipher_for(&self, me: &Me, number: bool) -> ServiceCipher<super::Keys> {
        let (keys, id): (_, ServiceId) = if number { (&self.numbers, me.pni().into()) } else { (&self.keys, me.aci().into()) };
        let roots = ServiceConfiguration::from(servers()).unidentified_sender_trust_roots;
        ServiceCipher::new(keys.clone(), roots, id.to_protocol_address(*DEFAULT_DEVICE_ID).expect("a name and a number")).with_session_lock(self.lock.clone())
    }

    async fn envelope(self: &Rc<Self>, e: Envelope, ack: AckHandle) {
        let Ok(room) = self.room.clone().acquire_owned().await else { return };
        let mut row = None;
        let said = if e.r#type() == Type::ServerDeliveryReceipt {
            e.parse_source_service_id().map(|who| Said::Receipt { chat: String::new(), wids: vec![e.client_timestamp().to_string()], who: self.named(&who), state: State::Delivered }).into_iter().collect()
        } else {
            match self.open_envelope(&e) {
                Some(Opened::Content(id)) => { row = Some(id); self.take(id).await }
                Some(Opened::Broken(from)) => self.broken(&e, from).await,
                Some(Opened::Nothing | Opened::Before) => vec![],
                // The records are in trouble, so Signal keeps the message.
                None => return,
            }
        };
        for s in said { self.voice.say(s); }
        let (kept, s) = (self.kept(), self.clone());
        spawn_local(async move {
            if kept.await { if let Some(id) = row { s.forget_opened(id); } ack.ack(); }
            drop(room);
        });
    }

    /// Opens one. The session's next step and what was inside are written down together.
    fn open_envelope(&self, e: &Envelope) -> Option<Opened> {
        let me = self.me()?;
        let number = e.parse_destination_service_id().is_some_and(|d| d.kind() == ServiceIdKind::Pni);
        let mut cipher = self.cipher_for(&me, number);
        self.keys.begin().map_err(|e| log::error!("{e}")).ok()?;
        let result = match at_once(cipher.open_envelope(e.clone(), &mut rand::rng())) {
            Some(Ok(Some(c))) => {
                let m = c.metadata;
                let head = Head {
                    from: key(&m.sender), device: m.sender_device.into(), at: m.client_timestamp.timestamp_millis() as u64, server: m.server_timestamp.timestamp_millis() as u64,
                    receipt: m.needs_receipt, number, pni: m.pni_verified.map(|p| key(&p.into())),
                };
                self.keys.db().execute("INSERT INTO opened(head, body) VALUES(?, ?)", rusqlite::params![serde_json::to_string(&head).unwrap_or_default(), c.body.into_proto().encode_to_vec()])
                    .map(|_| Opened::Content(self.keys.db().last_insert_rowid()))
            }
            Some(Ok(None)) => Ok(Opened::Nothing),
            Some(Err(e)) => { self.keys.give_up(); return Some(failed(e)); }
            None => { self.keys.give_up(); log::error!("a step that waits"); return None; }
        };
        match result.and_then(|o| self.keys.commit().map(|_| o)) { Ok(o) => Some(o), Err(e) => { log::error!("{e}"); self.keys.give_up(); None } }
    }

    /// What an opened one means, once the chats know who wrote and where
    async fn take(self: &Rc<Self>, id: i64) -> Vec<Said> {
        let found = self.keys.db().query_row("SELECT head, body FROM opened WHERE id = ?", [id], |r| Ok((r.get::<_, String>(0)?, r.get::<_, Vec<u8>>(1)?)));
        let Ok((head, body)) = found else { return vec![] };
        let (Ok(head), Ok(content)) = (serde_json::from_str::<Head>(&head), Content::decode(body.as_slice())) else { return vec![] };
        self.hear(head, content).await
    }
    fn forget_opened(&self, id: i64) { if let Err(e) = self.keys.db().execute("DELETE FROM opened WHERE id = ?", [id]) { log::error!("{e}"); } }

    /// What was opened when the phone went off
    pub async fn left_over(self: &Rc<Self>) {
        let ids: Vec<i64> = { let db = self.keys.db(); let all = db.prepare("SELECT id FROM opened ORDER BY id").and_then(|mut q| q.query_map([], |r| r.get(0)).and_then(Iterator::collect)); all.unwrap_or_default() };
        for id in ids {
            for s in self.take(id).await { self.voice.say(s); }
            if self.kept().await { self.forget_opened(id); }
        }
    }

    /// A message that can't be read. Its sender is asked for it once more, which also begins a
    /// new session. Only if it doesn't come does the chat say that something was there.
    async fn broken(&self, e: &Envelope, from: Option<(ServiceId, DeviceId)>) -> Vec<Said> {
        let Some((who, device)) = from.or_else(|| Some((e.parse_source_service_id()?, DeviceId::try_from(e.source_device_id()).ok()?))) else { return vec![] };
        if self.is_me(&key(&who)) { return vec![]; }
        let now = crate::app::now();
        let new = self.keys.db().execute("INSERT OR IGNORE INTO missed(who, at, since) VALUES(?, ?, ?)", rusqlite::params![key(&who), e.client_timestamp() as i64, now]).unwrap_or(0);
        let often = { let mut r = self.resets.borrow_mut(); r.retain(|t| now - t < 3600); let often = r.len() >= RESETS; if !often { r.push_back(now); } often };
        if new > 0 && !often && let Err(e) = self.once_more(e, who, device).await { log::warn!("asking once more: {e}"); }
        vec![]
    }

    async fn once_more(&self, e: &Envelope, who: ServiceId, device: DeviceId) -> Result<(), Box<dyn std::error::Error>> {
        let (Some(line), Some(body)) = (self.line(), &e.content) else { return Ok(()) };
        let (words, kind) = match e.r#type() {
            Type::UnidentifiedSender => { let inside = at_once(sealed_sender_decrypt_to_usmc(body, &self.keys)).ok_or("waits")??; (inside.contents()?.to_vec(), inside.msg_type()?) }
            Type::PrekeyMessage => (body.clone(), CiphertextMessageType::PreKey),
            Type::DoubleRatchet => (body.clone(), CiphertextMessageType::Whisper),
            _ => return Ok(()),
        };
        let error = DecryptionErrorMessage::for_original(&words, kind, Timestamp::from_epoch_millis(e.client_timestamp()), device.into())?;
        let address = who.to_protocol_address(device)?;
        let known = at_once(self.keys.load_session(&address)).ok_or("waits")??.and_then(|s| s.remote_registration_id().ok());
        let registration = match known { Some(r) => r, None => line.id().get_pre_key(&who, device).await?.registration_id()? };
        let content = base64::engine::general_purpose::STANDARD.encode(PlaintextContent::from(error).serialized());
        let message = OutgoingPushMessage { r#type: Type::PlaintextContent as u32, destination_device_id: device, destination_registration_id: registration, content };
        line.id().send_messages(OutgoingPushMessages { destination: who, timestamp: self.stamp(), messages: vec![message], online: false }).await?;
        Ok(())
    }

    /// Somebody couldn't read a message of the owner's. It goes out again in a new session.
    pub async fn say_again(&self, from: &str, device: u32, error: &DecryptionErrorMessage) {
        let (Some(who), Ok(device)) = (whom(from), DeviceId::try_from(device)) else { return };
        let Ok(address) = who.to_protocol_address(device) else { return };
        if error.device_id() != u32::from(*DEFAULT_DEVICE_ID) { return; }
        let session = at_once(self.keys.load_session(&address)).and_then(Result::ok).flatten();
        if let (Some(key), Some(session)) = (error.ratchet_key(), session) && session.current_ratchet_key_matches(key).unwrap_or(false) { at_once(self.keys.delete_session(&address)); }
        let at = error.timestamp().epoch_millis();
        let found = self.keys.db().query_row("SELECT whom, body FROM sent WHERE at = ?", [at as i64], |r| Ok((r.get::<_, String>(0)?, r.get::<_, Vec<u8>>(1)?))).ok();
        let body = found.filter(|(whom, _)| whom == from || self.members(whom).iter().any(|m| m == from)).and_then(|(_, b)| Content::decode(b.as_slice()).ok()?.content).and_then(body_of);
        let body = body.unwrap_or_else(|| NullMessage::generate(&mut rand::rng()).into());
        if self.deliver_to(&who, body, at, false).await.is_err() { log::info!("it couldn't be sent again"); }
    }

    pub async fn sender(&self, line: &Rc<Line>) -> Result<MessageSender<super::Keys>, ServiceError> {
        let me = self.me().ok_or(ServiceError::Unauthorized)?;
        let (own, number) = (self.keys.get_identity_key_pair().await?, self.numbers.get_identity_key_pair().await?);
        Ok(MessageSender::new(line.id(), line.open().await?, line.push.clone(), self.cipher_for(&me, false), self.keys.clone(), me.aci(), me.pni(), own, Some(number), *DEFAULT_DEVICE_ID))
    }

    /// Signal's word that this is the owner, for the others to check
    pub async fn pass(&self, line: &Line) -> Result<SenderCertificate, ServiceError> {
        let now = crate::app::now_ms() as u64;
        if let Some((pass, _)) = line.pass.borrow().as_ref().filter(|p| p.1 > now + 600_000) { return Ok(pass.clone()); }
        let pass = line.id().get_uuid_only_sender_certificate().await?;
        *line.pass.borrow_mut() = Some((pass.clone(), pass.expiration()?.epoch_millis()));
        Ok(pass)
    }

    pub fn group_line(&self, line: &Line, open: SignalWebSocket<Unidentified>) -> Option<Groups> {
        let me = self.me()?;
        Some(GroupsManager::new(ServiceIds { aci: me.aci, pni: me.pni }, line.push.clone(), open, InMemoryCredentialsCache::default(), ServiceConfiguration::from(servers()).zkgroup_server_public_params))
    }

    /// What has to be done now and then, once all messages are there
    async fn upkeep(self: &Rc<Self>, line: &Rc<Line>) -> Result<(), ServiceError> {
        let Some(me) = self.me() else { return Ok(()) };
        let now = crate::app::now();
        let due = |name: &str, each: i64| self.keys.fact::<i64>(name).ok().flatten().is_none_or(|t| now - t >= each || t > now);
        let done = |name: &str| if let Err(e) = self.keys.set(name, &now) { log::error!("{e}"); };
        let profile = ProfileKey::create(me.profile);
        let mut account = AccountManager::new(line.push.clone(), line.id(), Some(profile));
        if due("keys-at", DAY / 2) {
            account.update_pre_key_bundle(&mut self.keys.clone(), ServiceIdKind::Aci).await?;
            account.update_pre_key_bundle(&mut self.numbers.clone(), ServiceIdKind::Pni).await?;
            done("keys-at");
        }
        if due("about-at", DAY) {
            let ids = (self.keys.get_local_registration_id().await?, self.numbers.get_local_registration_id().await?);
            account.set_account_attributes(join::attributes(ids, &profile, me.lock.clone())).await?;
            done("about-at");
        }
        if self.keys.fact::<String>("named").ok().flatten().as_ref() != Some(&me.name) {
            let name = libsignal_service::profile_name::ProfileName { given_name: me.name.as_str(), family_name: None };
            match account.upload_versioned_profile_without_avatar(me.aci(), name, None, None, true, &mut rand::rng()).await {
                Ok(()) => { let _ = self.keys.set("named", &me.name); }
                Err(e) => log::warn!("the owner's name: {e}"),
            }
        }
        let old: Vec<(String, i64)> = {
            let db = self.keys.db();
            let _ = db.execute("DELETE FROM sent WHERE at < ?", [(now - KEPT) * 1000]);
            let _ = db.execute("DELETE FROM missed WHERE since < ?", [now - KEPT]);
            let all = db.prepare("SELECT who, at FROM missed WHERE NOT said AND since < ?").and_then(|mut q| q.query_map([now - WAIT], |r| Ok((r.get(0)?, r.get(1)?))).and_then(Iterator::collect));
            all.unwrap_or_default()
        };
        for (who, at) in old {
            self.voice.say(self.unreadable(&who, at));
            let _ = self.keys.db().execute("UPDATE missed SET said = 1 WHERE who = ? AND at = ?", rusqlite::params![who, at]);
        }
        // Until the next one is due
        sleep(Duration::from_secs(DAY as u64 / 2)).await;
        Box::pin(self.upkeep(line)).await
    }
}

fn body_of(c: libsignal_service::proto::content::Content) -> Option<ContentBody> {
    use libsignal_service::proto::content::Content::*;
    Some(match c { DataMessage(m) => m.into(), EditMessage(m) => m.into(), _ => return None })
}

fn failed(e: ServiceError) -> Opened {
    let (inner, from) = match &e {
        ServiceError::SealedSenderDecryptionError(s) => (Some(&s.inner), s.sender.as_ref().and_then(|a| Some((ServiceId::parse_from_service_id_string(a.name())?, a.device_id())))),
        ServiceError::SignalProtocolError(p) => (Some(p), None),
        _ => (None, None),
    };
    match inner {
        // It was opened before the phone went off.
        Some(SignalProtocolError::DuplicatedMessage(..) | SignalProtocolError::SealedSenderSelfSend) => Opened::Before,
        Some(p) => { log::warn!("a message that can't be opened: {}", format!("{p:?}").split(['(', '{', ' ']).next().unwrap_or("?")); Opened::Broken(from) }
        None => { log::warn!("a message that can't be opened: {}", join::plain(&e)); Opened::Nothing }
    }
}
