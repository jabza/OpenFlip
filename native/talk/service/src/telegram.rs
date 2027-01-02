//! Telegram, through its own library. That runs in openflip-telegram and talks JSON:
//! every question may get an answer, and news come in between. Here both become what
//! the rest of the service understands. Telegram keeps all chats itself, so only the
//! part that somebody looks at is copied into the records.
use crate::net::*;
use crate::number;
use crate::read::{self, news};
use crate::store::{Kind, New, Quote, State};
use base64::{Engine, prelude::BASE64_STANDARD};
use serde_json::{Value, json};
use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;
use tokio::io::{AsyncBufReadExt, AsyncWriteExt, BufReader};
use tokio::sync::{mpsc, oneshot};
use tokio::time::Instant;

mod call;

// my.telegram.org gives these to whoever builds a program for Telegram.
const KEYS: (Option<&str>, Option<&str>) = (option_env!("TELEGRAM_API_ID"), option_env!("TELEGRAM_API_HASH"));
const PAGE: usize = 30;          // messages, for about six screens
const CHATS: usize = 100;        // at once
const MOST: [usize; 2] = [6, 2]; // times that, in the list and in the archive
const MEMBERS: usize = 200;
const FOREVER: i64 = 366 * 86400;
const ANSWERS: Duration = Duration::from_secs(6);

// --- the library ---

#[derive(Debug)]
struct Fault { code: i64, message: String }
impl Fault {
    /// Nothing will make it work, so it's over.
    fn for_good(&self) -> bool { !matches!(self.code, 401 | 406 | 420 | 429 | 500..) }
}
type Answer = Result<Value, Fault>;

/// What to do with an answer
enum Later {
    Nothing,
    Task(oneshot::Sender<Answer>),
    Joined,
    Chats { archive: bool, turn: usize },
    Me,
    Page { chat: i64, before: i64, left: usize, newest: bool, tries: usize },
    Took { id: i64, chat: i64, wid: String },
    Check { chat: i64, wid: i64 },
    Changed,
    Quoted { chat: i64, wid: i64 },
    Calls(u64),
    There,
}

#[derive(Clone)]
struct Td { line: mpsc::UnboundedSender<String>, waiting: Arc<Mutex<HashMap<u64, Later>>>, next: Arc<AtomicU64> }
impl Td {
    fn new(line: mpsc::UnboundedSender<String>) -> Td { Td { line, waiting: Default::default(), next: Default::default() } }
    fn tell(&self, mut what: Value, later: Later) {
        if !matches!(later, Later::Nothing) {
            let n = self.next.fetch_add(1, Ordering::Relaxed);
            what["@extra"] = n.into();
            self.waiting.lock().unwrap().insert(n, later);
        }
        let _ = self.line.send(what.to_string());
    }
    fn say(&self, what: Value) { self.tell(what, Later::Nothing) }
    async fn call(&self, what: Value) -> Answer {
        let (done, wait) = oneshot::channel();
        self.tell(what, Later::Task(done));
        wait.await.unwrap_or(Err(Fault { code: 500, message: "closed".into() }))
    }
    fn later(&self, v: &Value) -> Option<Later> { self.waiting.lock().unwrap().remove(&v["@extra"].as_u64()?) }
}

fn kind(v: &Value) -> &str { v["@type"].as_str().unwrap_or("") }
fn int(v: &Value) -> i64 { v.as_i64().or_else(|| v.as_str()?.parse().ok()).unwrap_or(0) }
fn is(v: &Value) -> bool { v.as_bool().unwrap_or(false) }
fn words(v: &Value) -> &str { v.as_str().unwrap_or("") }
/// Of a formattedText. Words can hide a link, which then stands behind them.
fn said(v: &Value) -> String {
    let text = words(&v["text"]);
    // Telegram counts in halves of UTF-16.
    let mut links: Vec<(i64, &str)> = list(&v["entities"]).iter().filter(|e| kind(&e["type"]) == "textEntityTypeTextUrl").filter_map(|e| {
        let (from, long, url) = (int(&e["offset"]), int(&e["length"]), words(&e["type"]["url"]));
        let shown: Vec<u16> = text.encode_utf16().skip(from.max(0) as usize).take(long.max(0) as usize).collect();
        let bare = |s: &str| s.trim_start_matches("https://").trim_start_matches("http://").trim_end_matches('/').to_lowercase();
        (bare(&String::from_utf16_lossy(&shown)) != bare(url)).then_some((from + long, url))
    }).collect();
    if links.is_empty() { return read::words(text); }
    links.sort_by_key(|l| l.0);
    let (mut out, mut at, mut links) = (String::new(), 0, links.into_iter().peekable());
    for c in text.chars().map(Some).chain([None]) {
        while let Some((_, url)) = links.next_if(|l| l.0 <= at || c.is_none()) { out += &format!(" ({url})"); }
        let Some(c) = c else { break };
        out.push(c);
        at += c.len_utf16() as i64;
    }
    read::words(&out)
}
fn list(v: &Value) -> &[Value] { v.as_array().map_or(&[], Vec::as_slice) }
fn key(id: i64) -> String { format!("t:{id}") }
fn id(key: &str) -> i64 { key.strip_prefix("t:").and_then(|k| k.parse().ok()).unwrap_or(0) }
fn plain(text: &str) -> Value { json!({"@type": "formattedText", "text": text}) }

// --- what is known ---

struct User { name: String, person: bool }
#[derive(Default)]
struct Group { member: bool, admin: bool, posts: bool, may_add: bool, may_name: bool, muzzled: bool, channel: bool, count: i64 }
#[derive(Clone, Copy, PartialEq)]
enum Sort { Person(i64), Basic(i64), Super(i64) }
struct Chat {
    sort: Sort, title: String, permits: Value, settings: Value, muted: i64, // None of its own: 0, and then the scope's
    places: [(i64, bool); 2], // In the list and in the archive: its order, and whether it's pinned
    at: i64, unread: i64, marked: bool, mentions: i64, vanish: i64, blocked: bool, callable: bool,
    read: i64,                // by the others, up to this one
    last: i64,                // that the records have
    open: bool, told: Option<Facts>,
}

struct Telegram {
    dir: PathBuf, voice: Voice, td: Td,
    me: i64, users: HashMap<i64, User>, chats: HashMap<i64, Chat>, groups: HashMap<i64, Group>, // by the chat's number
    scopes: [i64; 3],         // Until when people, groups and channels are muted
    state: String, number: String, joining: Joining, fresh: bool,
    on: bool, wifi: bool,
    leaving: bool, until: Option<Instant>,
    check: Option<Instant>,    // Until then it should have said that the connection is alive.
    films: String,            // The robot that finds them
    talks: Vec<call::Talk>, turned_away: Vec<i64>, // Calls, and those that came while there was another
}

fn mute(seconds: i64) -> i64 { if seconds == 0 { 0 } else if seconds > FOREVER { -1 } else { crate::app::now() + seconds } }

pub fn start(dir: PathBuf, voice: Voice) -> mpsc::UnboundedSender<Ask> {
    let (ask, asked) = mpsc::unbounded_channel();
    tokio::spawn(async move {
        let end = voice.clone();
        if let Err(e) = run(program(), keys(), dir, voice, asked).await { log::error!("Telegram: {e}"); }
        end.say(Said::Stopped);
    });
    ask
}

fn program() -> PathBuf {
    if let Some(p) = std::env::var_os("OPENFLIP_TELEGRAM") { return p.into(); }
    std::env::current_exe().ok().and_then(|p| Some(p.parent()?.join("openflip-telegram"))).filter(|p| p.exists()).unwrap_or_else(|| "/usr/libexec/openflip-telegram".into())
}

async fn run(program: PathBuf, keys: Option<((i64, String), bool)>, dir: PathBuf, voice: Voice, mut asked: mpsc::UnboundedReceiver<Ask>) -> std::io::Result<()> {
    let child = keys.as_ref().and_then(|_| tokio::process::Command::new(program).stdin(std::process::Stdio::piped()).stdout(std::process::Stdio::piped()).kill_on_drop(true).spawn()
        .map_err(|e| log::error!("Telegram's library: {e}")).ok());
    let (Some((api, test)), Some(mut child)) = (keys, child) else {
        // This build can't talk to Telegram. It says so, and waits until it's let go.
        voice.say(Said::Trouble(Trouble::NotBuilt));
        while let Some(a) = asked.recv().await { match a { Ask::Join(_) => voice.say(Said::Out(Trouble::NotBuilt)), Ask::Leave | Ask::Quit => break, _ => {} } }
        return Ok(());
    };
    let (mut to, from) = (child.stdin.take().unwrap(), child.stdout.take().unwrap());
    let (line, mut lines) = mpsc::unbounded_channel::<String>();
    let writes = tokio::spawn(async move { while let Some(mut l) = lines.recv().await { l.push('\n'); if to.write_all(l.as_bytes()).await.is_err() { break; } } });
    let mut from = BufReader::new(from);
    let mut t = Telegram::new(dir, voice, Td::new(line));
    let mut buffer = vec![];
    loop {
        let until = [t.until, t.check].into_iter().flatten().min().unwrap_or_else(|| Instant::now() + Duration::from_secs(3600));
        tokio::select! {
            n = from.read_until(b'\n', &mut buffer) => {
                if n? == 0 { break; }
                // An answer with a whole chat in it is large, and its memory isn't kept.
                let v = serde_json::from_slice::<Value>(&buffer);
                buffer.clear();
                buffer.shrink_to(1 << 16);
                let Ok(v) = v else { continue };
                if kind(&v) == "updateAuthorizationState" && kind(&v["authorization_state"]) == "authorizationStateWaitTdlibParameters" { t.parameters(&api, test); continue; }
                if !t.heard(v) { break; }
            }
            ask = asked.recv() => match ask { Some(a) => t.asked(a), None => break },
            // To name the network again makes new connections.
            _ = tokio::time::sleep_until(until) => if t.check.take_if(|c| *c <= Instant::now()).is_some() { t.network(); } else if t.late() { break; },
        }
    }
    let _ = child.kill().await;
    writes.abort();
    if t.leaving { let _ = std::fs::remove_dir_all(&t.dir); }
    Ok(())
}

/// The number and the secret of this program. A try has those of Telegram's own example,
/// which only its test servers take.
fn keys() -> Option<((i64, String), bool)> {
    if std::env::var_os("OPENFLIP_TELEGRAM_TEST").is_some() { return Some(((94575, "a3406de8d171bb422bb6ddf3bbd800e2".into()), true)); }
    Some(((KEYS.0?.trim().parse().ok()?, KEYS.1.map(str::trim).filter(|k| !k.is_empty())?.to_string()), false))
}

impl Telegram {
    fn new(dir: PathBuf, voice: Voice, td: Td) -> Telegram {
        Telegram { dir, voice, td, me: 0, users: HashMap::new(), chats: HashMap::new(), groups: HashMap::new(), scopes: [0; 3], state: String::new(), number: String::new(),
                   joining: Joining::default(), fresh: false, on: true, wifi: true, leaving: false, until: None, check: None, films: "gif".into(), talks: vec![], turned_away: vec![] }
    }

    fn parameters(&self, api: &(i64, String), test: bool) {
        for (name, value) in [("message_unload_delay", json!({"@type": "optionValueInteger", "value": "60"})), ("use_storage_optimizer", json!({"@type": "optionValueBoolean", "value": true})),
                              ("online", json!({"@type": "optionValueBoolean", "value": false}))] {
            self.td.say(json!({"@type": "setOption", "name": name, "value": value}));
        }
        self.network();
        self.td.say(json!({"@type": "setTdlibParameters", "use_test_dc": test, "database_directory": self.dir, "files_directory": self.dir.join("files"), "use_file_database": true,
            "use_chat_info_database": true, "use_message_database": true, "use_secret_chats": false, "api_id": api.0, "api_hash": api.1, "system_language_code": "en",
            "device_model": "OpenFlip", "system_version": "Linux", "application_version": env!("CARGO_PKG_VERSION")}));
        // Only where the web is behind a gate, as on a build server
        if let Some((host, port)) = std::env::var("OPENFLIP_TELEGRAM_PROXY").ok().as_deref().and_then(|p| p.split_once(':')) {
            self.td.say(json!({"@type": "addProxy", "proxy": {"@type": "proxy", "server": host, "port": port.parse::<i64>().unwrap_or(0), "type": {"@type": "proxyTypeSocks5"}}, "enable": true}));
        }
    }
    fn network(&self) {
        let how = if !self.on { "networkTypeNone" } else if self.wifi { "networkTypeWiFi" } else { "networkTypeMobile" };
        self.td.say(json!({"@type": "setNetworkType", "type": {"@type": how}}));
    }
    /// It had its time to say goodbye.
    fn late(&mut self) -> bool {
        if self.until.take().is_none() { return false; }
        if self.leaving && self.state != "destroy" {
            self.state = "destroy".into();
            self.td.say(json!({"@type": "destroy"}));
            self.until = Some(Instant::now() + Duration::from_secs(3));
            return false;
        }
        true
    }

    // --- what it says ---

    /// False when it's over
    fn heard(&mut self, v: Value) -> bool {
        if let Some(later) = self.td.later(&v) {
            let fault = (kind(&v) == "error").then(|| Fault { code: int(&v["code"]), message: words(&v["message"]).into() });
            self.answered(later, match fault { Some(f) => Err(f), None => Ok(v) });
            return true;
        }
        let chat = int(&v["chat_id"]);
        match kind(&v) {
            "updateAuthorizationState" => return self.authorization(&v["authorization_state"]),
            "updateConnectionState" => {
                let online = match kind(&v["state"]) { "connectionStateReady" => Online::Online, "connectionStateWaitingForNetwork" => Online::Offline, _ => Online::Connecting };
                self.voice.say(Said::Online(online));
                if online == Online::Online && self.state == "authorizationStateReady" { self.voice.say(Said::CaughtUp); }
            }
            "updateUser" => self.user(&v["user"]),
            "updateBasicGroup" => { let g = &v["basic_group"]; self.group(-int(&g["id"]), g, false); }
            "updateSupergroup" => { let g = &v["supergroup"]; self.group(-1_000_000_000_000 - int(&g["id"]), g, is(&g["is_channel"])); }
            "updateScopeNotificationSettings" => {
                let which = match kind(&v["scope"]) { "notificationSettingsScopePrivateChats" => 0, "notificationSettingsScopeGroupChats" => 1, _ => 2 };
                self.scopes[which] = mute(int(&v["notification_settings"]["mute_for"]));
                for c in self.chats.keys().copied().collect::<Vec<_>>() { self.facts(c); }
            }
            "updateNewChat" => self.chat(&v["chat"]),
            "updateChatTitle" => self.with(chat, |c| c.title = words(&v["title"]).into()),
            "updateChatPermissions" => self.with(chat, |c| c.permits = v["permissions"].clone()),
            "updateChatNotificationSettings" => self.with(chat, |c| c.settle(&v["notification_settings"])),
            "updateChatMessageAutoDeleteTime" => self.with(chat, |c| c.vanish = int(&v["message_auto_delete_time"])),
            "updateChatBlockList" => self.with(chat, |c| c.blocked = !v["block_list"].is_null()),
            "updateChatIsMarkedAsUnread" => self.with(chat, |c| c.marked = is(&v["is_marked_as_unread"])),
            "updateChatUnreadMentionCount" | "updateMessageMentionRead" => self.with(chat, |c| c.mentions = int(&v["unread_mention_count"])),
            "updateChatReadInbox" => self.with(chat, |c| c.unread = int(&v["unread_count"])),
            "updateChatReadOutbox" => if let Some(c) = self.chats.get_mut(&chat) {
                c.read = int(&v["last_read_outbox_message_id"]);
                self.voice.say(Said::ReadUntil { chat: key(chat), order: c.read });
            },
            "updateChatPosition" => self.with(chat, |c| c.placed(&v["position"])),
            "updateChatDraftMessage" => self.with(chat, |c| for p in list(&v["positions"]) { c.placed(p); }),
            "updateChatLastMessage" => {
                self.with(chat, |c| { for p in list(&v["positions"]) { c.placed(p); } if !v["last_message"].is_null() { c.at = int(&v["last_message"]["date"]); } });
                self.newest(chat, &v["last_message"]);
            }
            // One of the owner's that's on its way is in the records already.
            "updateNewMessage" => { let m = &v["message"]; if m["sending_state"].is_null() { self.fresh_message(m); } }
            "updateOption" => if v["name"] == "animation_search_bot_username" { self.films = words(&v["value"]["value"]).into(); },
            "updateMessageSendSucceeded" => {
                let (m, was) = (&v["message"], int(&v["old_message_id"]).to_string());
                let (chat, id) = (int(&m["chat_id"]), int(&m["id"]));
                if let Some(c) = self.chats.get_mut(&chat) { c.last = c.last.max(id); }
                self.voice.say(Said::Sent { chat: key(chat), was, wid: id.to_string(), order: id, at: int(&m["date"]), source: vec![] });
            }
            "updateMessageSendFailed" => {
                let m = &v["message"];
                log::warn!("Telegram didn't take a message: {}", int(&v["error"]["code"]));
                self.voice.say(Said::NotSent { chat: key(int(&m["chat_id"])), wid: int(&v["old_message_id"]).to_string(), again: false });
                // It's sent as a new one if the owner tries again.
                self.td.say(json!({"@type": "deleteMessages", "chat_id": m["chat_id"], "message_ids": [m["id"]], "revoke": false}));
            }
            "updateMessageContent" | "updateMessageEdited" => self.td.tell(json!({"@type": "getMessageLocally", "chat_id": chat, "message_id": v["message_id"]}), Later::Changed),
            "updateMessageInteractionInfo" => self.voice.say(Said::Reactions { chat: key(chat), wid: int(&v["message_id"]).to_string(), list: reactions(&v["interaction_info"]) }),
            "updateMessageContentOpened" => self.voice.say(Said::HeardIt { chat: key(chat), wid: int(&v["message_id"]).to_string() }),
            "updateDeleteMessages" => if is(&v["is_permanent"]) && !is(&v["from_cache"]) {
                self.voice.say(Said::Erased { chat: key(chat), wids: list(&v["message_ids"]).iter().map(|i| int(i).to_string()).collect() });
            },
            "updateCall" => self.call(&v["call"]),
            "updateNewCallSignalingData" => self.signal(&v),
            "updateChatAction" => {
                let who = self.sender(&v["sender_id"]);
                if !who.is_empty() && self.chats.contains_key(&chat) { self.voice.say(Said::Writes { chat: key(chat), who, on: kind(&v["action"]) != "chatActionCancel" }); }
            }
            _ => {}
        }
        true
    }

    fn answered(&mut self, later: Later, answer: Answer) {
        match later {
            Later::Nothing => {}
            Later::Task(done) => { let _ = done.send(answer); }
            Later::There => { self.check = None; if answer.is_ok() { self.voice.say(Said::There); } }
            Later::Joined => if let Err(f) = answer { self.refused(&f); },
            Later::Me => if let Ok(u) = answer {
                self.me = int(&u["id"]);
                let number = words(&u["phone_number"]);
                self.voice.say(Said::In { key: key(self.me), name: name(&u), number: if number.is_empty() { String::new() } else { format!("+{}", number.trim_start_matches('+')) } });
                // A chat with oneself is for keeping things.
                self.voice.say(Said::Person { key: key(self.me), name: "Saved messages".into(), number: String::new(), also: String::new() });
                if self.fresh { self.voice.say(Said::Loading(0)); }
                self.load_chats(false, 0);
            },
            Later::Chats { archive, turn } => {
                let more = answer.is_ok() && turn + 1 < MOST[archive as usize];
                if self.fresh { self.voice.say(Said::Loading(if archive && !more { -1 } else { (self.chats.len() as i64 / 4).min(95) })); }
                if more { self.load_chats(archive, turn + 1); } else if !archive { self.load_chats(true, 0); } else { self.fresh = false; }
            }
            Later::Page { chat, before, left, newest, tries } => match answer {
                Ok(v) => self.page(chat, before, left, newest, tries, &v),
                Err(f) => log::warn!("Older messages: {} {}", f.code, f.message),
            },
            Later::Took { id, chat, wid } => match answer {
                Ok(m) => { let m = if kind(&m) == "messages" { m["messages"][0].clone() } else { m }; self.took(id, chat, &wid, &m); }
                Err(f) => { log::warn!("Telegram didn't take a message: {}", f.code); self.voice.say(Said::NotSent { chat: key(chat), wid, again: !f.for_good() }); }
            },
            Later::Check { chat, wid } => {
                let gone = Said::NotSent { chat: key(chat), wid: wid.to_string(), again: false };
                match answer {
                    Ok(m) => match kind(&m["sending_state"]) {
                        "messageSendingStatePending" => {}
                        "" => self.voice.say(Said::Sent { chat: key(chat), was: wid.to_string(), wid: wid.to_string(), order: wid, at: int(&m["date"]), source: vec![] }),
                        _ => self.voice.say(gone),
                    },
                    Err(_) => self.voice.say(gone),
                }
            }
            Later::Calls(id) => self.called(id, answer),
            Later::Changed => if let Ok(m) = answer && m["sending_state"].is_null() && let Some(n) = self.message(&m) { self.voice.say(Said::Changed { chat: key(int(&m["chat_id"])), new: Box::new(n) }); },
            Later::Quoted { chat, wid } => if let Ok(m) = answer && let Some(q) = self.message(&m) {
                let text = if q.kind == Kind::File { q.name } else { read::quote(&q.text) };
                self.voice.say(Said::Quoted { chat: key(chat), wid: wid.to_string(), quote: Quote { wid: q.wid, sender: q.sender, kind: q.kind, text } });
            },
        }
    }

    // --- joining ---

    fn step(&mut self, j: Joining) { self.joining = j.clone(); self.voice.say(Said::Joining(j)); }

    fn authorization(&mut self, v: &Value) -> bool {
        self.state = kind(v).into();
        let digits = |v: &Value| int(&v["length"]);
        match kind(v) {
            "authorizationStateWaitPhoneNumber" => if self.leaving { self.td.say(json!({"@type": "destroy"})); } else { self.give_number(); },
            "authorizationStateWaitCode" => {
                let info = &v["code_info"];
                let (way, n) = (way(&info["type"]), digits(&info["type"]));
                let hint = words(&info["type"]["phone_number_prefix"]).to_string();
                self.step(Joining { step: Step::Code, way, other: self::way(&info["next_type"]), digits: n, wait: int(&info["timeout"]).max(0) as u64, hint,
                                    trouble: if way == Way::None { Trouble::NoCode } else { Trouble::Fine } });
            }
            "authorizationStateWaitEmailAddress" => self.step(Joining { step: Step::Email, ..Joining::default() }),
            "authorizationStateWaitEmailCode" => {
                let info = &v["code_info"];
                self.step(Joining { step: Step::Code, way: Way::Email, digits: digits(info), hint: words(&info["email_address_pattern"]).into(), ..Joining::default() });
            }
            "authorizationStateWaitRegistration" => self.step(Joining { step: Step::FirstName, ..Joining::default() }),
            "authorizationStateWaitPassword" => self.step(Joining { step: Step::Password, hint: words(&v["password_hint"]).into(), ..Joining::default() }),
            // Telegram wants to be paid for the text message.
            "authorizationStateWaitPremiumPurchase" => self.voice.say(Said::Out(Trouble::NoCode)),
            "authorizationStateReady" => { self.fresh = self.joining.step != Step::Busy || !self.number.is_empty(); self.td.tell(json!({"@type": "getMe"}), Later::Me); }
            "authorizationStateClosed" => {
                if !self.leaving && self.until.is_none() { self.leaving = true; self.voice.say(Said::Out(Trouble::Ended)); }
                return false;
            }
            _ => {}
        }
        true
    }

    fn give_number(&mut self) {
        if self.number.is_empty() { return; }
        self.td.tell(json!({"@type": "setAuthenticationPhoneNumber", "phone_number": self.number, "settings": {"@type": "phoneNumberAuthenticationSettings", "is_current_phone_number": true}}), Later::Joined);
    }

    fn answer(&mut self, step: Step, said: &str) {
        let said = said.trim();
        let digits = || number::plain(said).trim_start_matches('+').to_string();
        let what = match step {
            Step::Code if self.joining.way == Way::Email => json!({"@type": "checkAuthenticationEmailCode", "code": {"@type": "emailAddressAuthenticationCode", "code": said}}),
            Step::Code => json!({"@type": "checkAuthenticationCode", "code": if self.joining.digits > 0 { digits() } else { said.to_string() }}),
            Step::Password => json!({"@type": "checkAuthenticationPassword", "password": said}),
            Step::Email => json!({"@type": "setAuthenticationEmailAddress", "email_address": said}),
            Step::FirstName => { let (first, last) = said.split_once(' ').unwrap_or((said, "")); json!({"@type": "registerUser", "first_name": first, "last_name": last.trim()}) }
            _ => return,
        };
        self.td.tell(what, Later::Joined);
    }

    fn refused(&mut self, f: &Fault) {
        let m = f.message.as_str();
        let trouble = if f.code == 429 || m.contains("FLOOD") || m.contains("Too Many") { Trouble::TooOften } else if m.contains("BANNED") || m.contains("DEACTIVATED") { Trouble::Banned }
            else if m.contains("UPDATE_APP") || m.contains("API_ID") { Trouble::Outdated } else if f.code >= 500 { Trouble::NoNetwork } else { Trouble::Wrong };
        log::warn!("Telegram refused a step: {} {}", f.code, if m.chars().all(|c| c.is_ascii_uppercase() || c == '_') { m } else { "" });
        if self.state == "authorizationStateWaitPhoneNumber" || matches!(trouble, Trouble::Banned | Trouble::Outdated) { self.voice.say(Said::Out(trouble)); return; }
        let mut j = self.joining.clone();
        (j.trouble, j.wait) = (trouble, 0);
        self.step(j);
    }

    // --- people and chats ---

    fn user(&mut self, u: &Value) {
        let id = int(&u["id"]);
        let (sort, number) = (kind(&u["type"]), words(&u["phone_number"]));
        let name = if sort == "userTypeDeleted" { "Deleted account".into() } else { name(u) };
        let number = if number.is_empty() { String::new() } else { format!("+{}", number.trim_start_matches('+')) };
        if id != self.me { self.voice.say(Said::Person { key: key(id), name: name.clone(), number, also: String::new() }); }
        self.users.insert(id, User { name, person: sort == "userTypeRegular" });
        self.facts(id);
    }

    fn group(&mut self, chat: i64, g: &Value, channel: bool) {
        let (status, rights) = (kind(&g["status"]), &g["status"]["rights"]);
        let owner = status == "chatMemberStatusCreator";
        let admin = owner || status == "chatMemberStatusAdministrator";
        let limits = &g["status"]["permissions"];
        let new = Group {
            member: if owner || status == "chatMemberStatusRestricted" { is(&g["status"]["is_member"]) } else { !matches!(status, "chatMemberStatusLeft" | "chatMemberStatusBanned") } && g["is_active"] != json!(false),
            admin, posts: owner || is(&rights["can_post_messages"]), may_add: owner || is(&rights["can_invite_users"]), may_name: owner || is(&rights["can_change_info"]),
            muzzled: status == "chatMemberStatusRestricted" && !is(&limits["can_send_basic_messages"]), channel, count: int(&g["member_count"]),
        };
        self.groups.insert(chat, new);
        self.facts(chat);
    }

    fn chat(&mut self, v: &Value) {
        let (id, t) = (int(&v["id"]), &v["type"]);
        let sort = match kind(t) { "chatTypePrivate" => Sort::Person(int(&t["user_id"])), "chatTypeBasicGroup" => Sort::Basic(int(&t["basic_group_id"])), "chatTypeSupergroup" => Sort::Super(int(&t["supergroup_id"])), _ => return };
        let mut c = Chat { sort, title: words(&v["title"]).into(), permits: v["permissions"].clone(), settings: Value::Null, muted: 0, places: [(0, false); 2], at: int(&v["last_message"]["date"]),
                           unread: int(&v["unread_count"]), marked: is(&v["is_marked_as_unread"]), mentions: int(&v["unread_mention_count"]), vanish: int(&v["message_auto_delete_time"]),
                           blocked: !v["block_list"].is_null(), callable: true, read: int(&v["last_read_outbox_message_id"]), last: 0, open: false, told: None };
        c.settle(&v["notification_settings"]);
        for p in list(&v["positions"]) { c.placed(p); }
        self.chats.insert(id, c);
        self.facts(id);
        self.newest(id, &v["last_message"]);
    }

    fn with(&mut self, chat: i64, change: impl FnOnce(&mut Chat)) { if let Some(c) = self.chats.get_mut(&chat) { change(c); self.facts(chat); } }

    /// Tells what changed about a chat, if anything did.
    fn facts(&mut self, chat: i64) {
        let Some(c) = self.chats.get(&chat) else { return };
        let g = self.groups.get(&chat);
        let person = if let Sort::Person(u) = c.sort { self.users.get(&u) } else { None };
        let scope = self.scopes[match (c.sort, g) { (Sort::Person(_), _) => 0, (_, Some(g)) if g.channel => 2, _ => 1 }];
        let may = |what: &str| is(&c.permits[what]);
        let listed = c.places.iter().any(|p| p.0 != 0);
        let archived = c.places[1].0 != 0;
        let pinned = c.places[archived as usize];
        let f = Facts {
            key: key(chat), group: !matches!(c.sort, Sort::Person(_)), listed, at: c.at, name: Some(c.title.clone()),
            archived: Some(archived), pinned: Some(if pinned.1 { pinned.0 } else { 0 }), muted: Some(if is(&c.settings["use_default_mute_for"]) { scope } else { c.muted }),
            unread: Some(if c.unread == 0 && c.marked { -1 } else { c.unread }), mentioned: Some(c.mentions > 0), vanish: Some(c.vanish), blocked: Some(c.blocked),
            closed: Some(match g { Some(g) if g.channel => !g.posts, Some(g) => !g.member || g.muzzled || (!g.admin && !may("can_send_basic_messages")), None => person.is_some_and(|u| u.name == "Deleted account") }),
            admin: Some(g.is_some_and(|g| g.admin)), may_add: Some(g.is_some_and(|g| g.may_add || (g.member && !g.channel && may("can_invite_users")))),
            may_name: Some(g.is_some_and(|g| g.may_name || (g.member && !g.channel && may("can_change_info")))),
            callable: Some(person.is_some_and(|u| u.person) && chat != self.me && c.callable), count: g.map(|g| g.count), ..Facts::default()
        };
        if c.told.as_ref() == Some(&f) { return; }
        let (was_listed, renamed) = (c.told.as_ref().is_some_and(|t| t.listed), c.told.as_ref().is_none_or(|t| t.name != f.name));
        // Channels and groups can write in their own name.
        if f.group && renamed { self.voice.say(Said::Person { key: key(chat), name: c.title.clone(), number: String::new(), also: String::new() }); }
        self.voice.say(Said::Chat(Box::new(f.clone())));
        if was_listed && !listed { self.voice.say(Said::Gone(key(chat))); }
        self.chats.get_mut(&chat).unwrap().told = Some(f);
    }

    fn load_chats(&self, archive: bool, turn: usize) {
        let which = if archive { "chatListArchive" } else { "chatListMain" };
        self.td.tell(json!({"@type": "loadChats", "chat_list": {"@type": which}, "limit": CHATS}), Later::Chats { archive, turn });
    }

    // --- messages ---

    /// The one that the list of chats shows. It may come long before the ones between.
    fn newest(&mut self, chat: i64, m: &Value) {
        let id = int(&m["id"]);
        let Some(c) = self.chats.get(&chat) else { return };
        if id == 0 || c.open || id <= c.last || !m["sending_state"].is_null() { return; }
        let Some(n) = self.message(m) else { return };
        self.quoted(m);
        self.chats.get_mut(&chat).unwrap().last = id;
        self.voice.say(Said::Page { chat: key(chat), list: vec![n], newest: true, before: 0, start: false });
    }

    fn fresh_message(&mut self, m: &Value) {
        let (chat, id) = (int(&m["chat_id"]), int(&m["id"]));
        let Some(n) = self.message(m) else { return };
        let old = self.knows_call(&m["content"]);
        let Some(c) = self.chats.get_mut(&chat) else { return };
        c.last = c.last.max(id);
        self.voice.say(Said::Message { chat: key(chat), new: Box::new(n), old });
        self.quoted(m);
    }

    /// Asks for the words that a message answers.
    fn quoted(&self, m: &Value) {
        let r = &m["reply_to"];
        if kind(r) != "messageReplyToMessage" || int(&r["message_id"]) == 0 { return; }
        self.td.tell(json!({"@type": "getRepliedMessage", "chat_id": m["chat_id"], "message_id": m["id"]}), Later::Quoted { chat: int(&m["chat_id"]), wid: int(&m["id"]) });
    }

    fn history(&self, chat: i64, before: i64, left: usize, newest: bool, tries: usize) {
        self.td.tell(json!({"@type": "getChatHistory", "chat_id": chat, "from_message_id": before, "offset": 0, "limit": left, "only_local": false}), Later::Page { chat, before, left, newest, tries });
    }

    /// It gives fewer than were asked for, as it likes. So it's asked until there are enough.
    fn page(&mut self, chat: i64, before: i64, left: usize, newest: bool, tries: usize, v: &Value) {
        let all: Vec<&Value> = list(&v["messages"]).iter().filter(|m| m["sending_state"].is_null()).collect();
        let lowest = list(&v["messages"]).iter().map(|m| int(&m["id"])).min();
        let messages: Vec<New> = all.iter().filter_map(|m| self.message(m)).collect();
        for m in &all { self.quoted(m); }
        if newest && let (Some(c), Some(top)) = (self.chats.get_mut(&chat), all.iter().map(|m| int(&m["id"])).max()) { c.last = c.last.max(top); }
        let n = messages.len();
        self.voice.say(Said::Page { chat: key(chat), list: messages, newest, before, start: lowest.is_none() });
        if let Some(lowest) = lowest && left > n && tries < 5 { self.history(chat, lowest, left - n, false, tries + 1); }
    }

    /// Who wrote it. Nobody if it was the owner.
    fn sender(&self, v: &Value) -> String {
        let id = if kind(v) == "messageSenderUser" { int(&v["user_id"]) } else { int(&v["chat_id"]) };
        if id == self.me || id == 0 { String::new() } else { key(id) }
    }

    fn message(&self, m: &Value) -> Option<New> {
        let (chat, id) = (int(&m["chat_id"]), int(&m["id"]));
        let c = self.chats.get(&chat)?;
        let mine = is(&m["is_outgoing"]);
        let sender = if mine { String::new() } else { self.sender(&m["sender_id"]) };
        let mut n = self.content(&m["content"], &sender)?;
        n.state = if !mine && !sender.is_empty() { State::Received } else if id <= c.read { State::Read } else { State::Sent };
        (n.wid, n.order, n.at, n.sender) = (id.to_string(), id, int(&m["date"]), sender);
        n.forwarded = !m["forward_info"].is_null();
        n.edited = int(&m["edit_date"]) > 0;
        n.mentions = is(&m["contains_unread_mention"]);
        n.once |= !m["self_destruct_type"].is_null();
        if n.once { (n.small, n.preview) = (false, vec![]); }
        n.reactions = reactions(&m["interaction_info"]);
        let r = &m["reply_to"];
        if kind(r) == "messageReplyToMessage" && int(&r["message_id"]) != 0 { n.quote = Some(Quote { wid: int(&r["message_id"]).to_string(), ..Quote::default() }); }
        Some(n)
    }

    fn whom(&self, v: &Value) -> String { let id = int(v); if id == self.me { "me".into() } else { key(id) } }

    fn content(&self, c: &Value, sender: &str) -> Option<New> {
        let caption = said(&c["caption"]);
        let tiny = |v: &Value| BASE64_STANDARD.decode(words(&v["minithumbnail"]["data"])).unwrap_or_default();
        let file = |small: bool| file(c, small);
        let with_file = |kind: Kind, v: &Value, text: String| New {
            kind, text, seconds: int(&v["duration"]), size: read::fit(int(&v["width"]), int(&v["height"])), bytes: file(false).map_or(0, size), preview: tiny(v), small: file(true).is_some(), ..New::default()
        };
        let news = |what: &str, whom: &[String]| Some(New { kind: Kind::News, text: news::of(what, whom), ..New::default() });
        Some(match kind(c) {
            "messageText" => New { text: said(&c["text"]), ..New::default() },
            "messagePhoto" => {
                let p = &c["photo"];
                let last = list(&p["sizes"]).last().unwrap_or(&Value::Null);
                New { size: read::fit(int(&last["width"]), int(&last["height"])), once: is(&c["is_secret"]), ..with_file(Kind::Photo, p, caption) }
            }
            "messageVideo" => New { once: is(&c["is_secret"]), ..with_file(Kind::Video, &c["video"], caption) },
            "messageAnimation" => New { once: is(&c["is_secret"]), ..with_file(Kind::Gif, &c["animation"], caption) },
            "messageVideoNote" => { let v = &c["video_note"]; let side = int(&v["length"]); New { once: is(&c["is_secret"]), size: read::fit(side, side), ..with_file(Kind::Video, v, String::new()) } }
            "messageSticker" => { let s = &c["sticker"]; New { size: read::fit_sticker(int(&s["width"]), int(&s["height"])), ..with_file(Kind::Sticker, s, words(&s["emoji"]).into()) } }
            "messageVoiceNote" => New { heard: is(&c["is_listened"]), ..with_file(Kind::Voice, &c["voice_note"], caption) },
            "messageAudio" => {
                let a = &c["audio"];
                let title = [&a["performer"], &a["title"]].into_iter().map(words).filter(|s| !s.is_empty()).collect::<Vec<_>>().join(" – ");
                New { name: if title.is_empty() { words(&a["file_name"]).into() } else { title }, ..with_file(Kind::Sound, a, caption) }
            }
            "messageDocument" => New { name: words(&c["document"]["file_name"]).into(), ..with_file(Kind::File, &c["document"], caption) },
            "messageLocation" | "messageLiveLocation" => New { kind: Kind::Place, place: place(if c["location"]["location"].is_object() { &c["location"]["location"] } else { &c["location"] }), ..New::default() },
            "messageVenue" => New { kind: Kind::Place, text: [&c["venue"]["title"], &c["venue"]["address"]].map(words).join("\n").trim().into(), place: place(&c["venue"]["location"]), ..New::default() },
            "messageContact" => {
                let p = &c["contact"];
                let number = words(&p["phone_number"]);
                New { kind: Kind::Person, text: name(p), name: if number.is_empty() || number.starts_with('+') || number.starts_with('0') { number.into() } else { format!("+{number}") }, ..New::default() }
            }
            "messagePoll" => {
                let p = &c["poll"];
                New { kind: Kind::Poll, text: said(&p["question"]), many: is(&p["allows_multiple_answers"]),
                      options: list(&p["options"]).iter().take(12).map(|o| (said(&o["text"]), int(&o["voter_count"]), is(&o["is_chosen"]))).collect(), ..New::default() }
            }
            "messageAnimatedEmoji" => New { text: words(&c["emoji"]).into(), ..New::default() },
            "messageDice" => New { text: format!("{} {}", words(&c["emoji"]), int(&c["value"])), ..New::default() },
            "messageCall" => New { kind: Kind::Call, heard: kind(&c["discard_reason"]) == "callDiscardReasonDeclined", video: is(&c["is_video"]), seconds: if matches!(kind(&c["discard_reason"]), "callDiscardReasonMissed" | "callDiscardReasonDeclined") { 0 } else { int(&c["duration"]).max(1) }, ..New::default() },
            "messageGroupCall" => New { kind: Kind::Call, video: is(&c["is_video"]), seconds: if is(&c["was_missed"]) { 0 } else { int(&c["duration"]).max(1) }, ..New::default() },
            // What is over doesn't come back.
            "messageExpiredPhoto" | "messageExpiredVideo" | "messageExpiredVideoNote" | "messageExpiredVoiceNote" => return None,
            // The same again, in the group that took its place
            "messageChatUpgradeTo" | "messageChatUpgradeFrom" => return None,
            "messagePaidMedia" => New { kind: Kind::Unknown, text: caption, ..New::default() },
            "messageRichMessage" | "messageWidget" | "messageGame" | "messageInvoice" | "messageStory" | "messageStakeDice" | "messageChecklist" | "messageGiveaway" | "messageGiveawayWinners" | "messageUnsupported" =>
                New { kind: Kind::Unknown, ..New::default() },
            "messageBasicGroupChatCreate" | "messageSupergroupChatCreate" => return news(news::MADE, &[]),
            "messageChatChangeTitle" => return news(news::NAMED, &[words(&c["title"]).replace('\n', " ")]),
            "messageChatChangePhoto" | "messageChatDeletePhoto" => return news(news::PHOTO, &[]),
            "messageChatAddMembers" => {
                let all: Vec<String> = list(&c["member_user_ids"]).iter().map(|u| self.whom(u)).collect();
                let alone = all.len() == 1 && (all[0] == sender || (sender.is_empty() && all[0] == "me"));
                return if alone { news(news::JOINED, &all) } else { news(news::ADDED, &all) };
            }
            "messageChatJoinByLink" | "messageChatJoinByRequest" | "messageChatJoinFromCommunity" | "messageContactRegistered" => return news(news::JOINED, &[if sender.is_empty() { "me".into() } else { sender.into() }]),
            "messageChatDeleteMember" => { let who = self.whom(&c["user_id"]); return if who == sender || (sender.is_empty() && who == "me") { news(news::LEFT, &[who]) } else { news(news::REMOVED, &[who]) }; }
            "messagePinMessage" => return news(news::PINNED, &[]),
            "messageChatSetMessageAutoDeleteTime" => return news(news::VANISH, &[int(&c["message_auto_delete_time"]).to_string()]),
            "messageCustomServiceAction" => return news(news::SAYS, &[words(&c["text"]).replace('\n', " ")]),
            _ => return news(news::OTHER, &[]),
        })
    }

    // --- what it is asked ---

    fn asked(&mut self, ask: Ask) {
        match ask {
            Ask::Join(number) => { self.number = number; if self.state == "authorizationStateWaitPhoneNumber" { self.give_number(); } }
            Ask::Answer(step, said) => self.answer(step, &said),
            Ask::OtherWay => self.td.tell(json!({"@type": "resendAuthenticationCode", "reason": {"@type": "resendCodeReasonUserRequest"}}), Later::Joined),
            Ask::Leave => {
                self.leaving = true;
                self.td.say(json!({"@type": if self.state == "authorizationStateReady" { "logOut" } else { "destroy" }}));
                self.until = Some(Instant::now() + Duration::from_secs(10));
            }
            Ask::Quit => { self.td.say(json!({"@type": "close"})); self.until = Some(Instant::now() + Duration::from_secs(6)); }
            Ask::Online { on, wifi } => if (on, wifi) != (self.on, self.wifi) { (self.on, self.wifi) = (on, wifi); self.network(); },
            // Any question does. Telegram has to answer this one, and in a few bytes.
            Ask::Look => { self.check = Some(Instant::now() + ANSWERS); self.td.tell(json!({"@type": "getCountryCode"}), Later::There); }
            Ask::Here(here) => self.td.say(json!({"@type": "setOption", "name": "online", "value": {"@type": "optionValueBoolean", "value": here}})),
            Ask::Open(chat) => {
                let chat = id(&chat);
                if let Some(c) = self.chats.get_mut(&chat) { c.open = true; }
                self.td.say(json!({"@type": "openChat", "chat_id": chat}));
                self.history(chat, 0, PAGE, true, 0);
            }
            Ask::Close(chat) => { let chat = id(&chat); if let Some(c) = self.chats.get_mut(&chat) { c.open = false; } self.td.say(json!({"@type": "closeChat", "chat_id": chat})); }
            Ask::Older { chat, before } => self.history(id(&chat), before, PAGE, false, 0),
            Ask::Writes(chat) => self.td.say(json!({"@type": "sendChatAction", "chat_id": id(&chat), "action": {"@type": "chatActionTyping"}})),
            Ask::Send(out) => self.send(*out),
            Ask::Check { chat, wid } => { let (chat, wid) = (id(&chat), wid.parse().unwrap_or(0)); self.td.tell(json!({"@type": "getMessageLocally", "chat_id": chat, "message_id": wid}), Later::Check { chat, wid }); }
            Ask::Do(n, job) => self.job(n, job),
            Ask::Fetch { id: n, at, small, to, most, .. } => {
                let (td, voice) = (self.td.clone(), self.voice.clone());
                tokio::spawn(async move { let got = fetch(&td, &at, small, &to, most).await; voice.say(Said::Loaded { id: n, small, got }); });
            }
            Ask::Films(turn, about) => { let (td, voice, bot) = (self.td.clone(), self.voice.clone(), self.films.clone()); tokio::spawn(async move { voice.say(Said::Films(turn, films(&td, &bot, &about).await)); }); }
            Ask::Film { what, file, to } => { let (td, voice) = (self.td.clone(), self.voice.clone()); tokio::spawn(async move { voice.say(Said::FilmHere(what, matches!(load(&td, file, 15, &to).await, Ok(Got::All)))); }); }
            Ask::Find(number) => { let (td, voice) = (self.td.clone(), self.voice.clone()); tokio::spawn(async move { let found = find(&td, &number).await; voice.say(Said::Found(found)); }); }
            Ask::Group { name, numbers } => { let (td, voice) = (self.td.clone(), self.voice.clone()); tokio::spawn(async move { let made = make_group(&td, &name, &numbers).await; voice.say(Said::Found(made)); }); }
            Ask::About(chat) => self.about(id(&chat)),
            Ask::Call(what) => self.calling(what),
        }
    }

    fn send(&self, o: Out) {
        let chat = id(&o.chat);
        let later = Later::Took { id: o.id, chat, wid: o.wid.clone() };
        if let Some(from) = &o.forwarded {
            self.td.tell(json!({"@type": "forwardMessages", "chat_id": chat, "from_chat_id": id(&from.chat), "message_ids": [from.wid.parse::<i64>().unwrap_or(0)]}), later);
            return;
        }
        let reply = o.quote.as_ref().and_then(|q| q.wid.parse::<i64>().ok()).map(|m| json!({"@type": "inputMessageReplyToMessage", "message_id": m}));
        self.td.tell(json!({"@type": "sendMessage", "chat_id": chat, "reply_to": reply, "input_message_content": outgoing(&o)}), later);
    }
    fn took(&self, id: i64, chat: i64, wid: &str, m: &Value) {
        let temporary = int(&m["id"]);
        // Forwarding can fail for one of them without an error.
        if temporary == 0 { self.voice.say(Said::NotSent { chat: key(chat), wid: wid.into(), again: false }); } else { self.voice.say(Said::Took { id, wid: temporary.to_string() }); }
    }

    fn job(&mut self, n: i64, job: Job) {
        let chat = id(job.chat());
        let number = |w: &str| w.parse::<i64>().unwrap_or(0);
        let archived = self.chats.get(&chat).is_some_and(|c| c.places[1].0 != 0);
        let group = self.chats.get(&chat).map(|c| c.sort);
        let sign = |e: &str| json!({"@type": "reactionTypeEmoji", "emoji": e});
        let mut all = match job {
            Job::Read { list, .. } => vec![json!({"@type": "viewMessages", "message_ids": list.iter().map(|m| number(&m.1)).collect::<Vec<_>>(), "source": {"@type": "messageSourceChatHistory"}, "force_read": true})],
            Job::Heard { target, .. } => vec![json!({"@type": "openMessageContent", "message_id": number(&target.wid)})],
            Job::Mark { what, on, .. } => vec![match what {
                Mark::Archive => json!({"@type": "addChatToList", "chat_list": {"@type": if on { "chatListArchive" } else { "chatListMain" }}}),
                Mark::Pin => json!({"@type": "toggleChatIsPinned", "chat_list": {"@type": if archived { "chatListArchive" } else { "chatListMain" }}, "is_pinned": on}),
                Mark::Unread => json!({"@type": "toggleChatIsMarkedAsUnread", "is_marked_as_unread": on}),
                Mark::Block => json!({"@type": "setMessageSenderBlockList", "sender_id": {"@type": "messageSenderUser", "user_id": chat}, "block_list": on.then(|| json!({"@type": "blockListMain"}))}),
                Mark::Mute => {
                    let mut s = self.chats.get(&chat).map_or(Value::Null, |c| c.settings.clone());
                    if !s.is_object() { s = json!({"@type": "chatNotificationSettings", "use_default_sound": true, "use_default_show_preview": true, "use_default_mute_stories": true, "use_default_story_sound": true,
                        "use_default_show_story_poster": true, "use_default_disable_pinned_message_notifications": true, "use_default_disable_mention_notifications": true}); }
                    (s["use_default_mute_for"], s["mute_for"]) = (false.into(), (if on { i32::MAX } else { 0 }).into());
                    json!({"@type": "setChatNotificationSettings", "notification_settings": s})
                }
            }],
            Job::React { target, emoji, was } => {
                let m = number(&target.wid);
                if emoji.is_empty() { vec![json!({"@type": "removeMessageReaction", "message_id": m, "reaction_type": sign(&was)})] }
                else { vec![json!({"@type": "addMessageReaction", "message_id": m, "reaction_type": sign(&emoji), "is_big": false, "update_recent_reactions": true})] }
            }
            Job::TakeBack(target) => vec![json!({"@type": "deleteMessages", "message_ids": [number(&target.wid)], "revoke": true})],
            Job::Hide(target) => vec![json!({"@type": "deleteMessages", "message_ids": [number(&target.wid)], "revoke": false})],
            Job::Edit { target, text, kind, .. } => vec![if Kind::of(kind) == Kind::Words { json!({"@type": "editMessageText", "message_id": number(&target.wid), "input_message_content": {"@type": "inputMessageText", "text": plain(&text)}}) }
                else { json!({"@type": "editMessageCaption", "message_id": number(&target.wid), "caption": plain(&text)}) }],
            // The messages of a large group are everybody's.
            Job::Clear(_) if matches!(group, Some(Sort::Super(_))) => vec![],
            Job::Clear(_) => vec![json!({"@type": "deleteChatHistory", "remove_from_chat_list": true, "revoke": false})],
            Job::Leave(_) => vec![json!({"@type": "leaveChat"}), json!({"@type": "deleteChatHistory", "remove_from_chat_list": true, "revoke": false})],
            Job::Vanish { seconds, .. } => vec![json!({"@type": "setChatMessageAutoDeleteTime", "message_auto_delete_time": seconds})],
            Job::Vote { target, options } => vec![json!({"@type": "setPollAnswer", "message_id": number(&target.wid), "option_ids": options})],
            Job::Name { name, .. } => vec![json!({"@type": "setChatTitle", "title": name})],
            Job::Add { number, .. } => vec![json!({"@type": "searchUserByPhoneNumber", "phone_number": number}), json!({"@type": "addChatMember", "forward_limit": 100})],
            Job::Remove { who, .. } => vec![json!({"@type": "setChatMemberStatus", "member_id": {"@type": "messageSenderUser", "user_id": id(&who)}, "status": {"@type": "chatMemberStatusLeft"}})],
        };
        for a in &mut all { a["chat_id"] = chat.into(); }
        let (td, voice) = (self.td.clone(), self.voice.clone());
        tokio::spawn(async move {
            let mut found = Value::Null;
            for mut a in all {
                if kind(&a) == "addChatMember" { a["user_id"] = found.clone(); }
                match td.call(a).await {
                    Ok(v) => found = v["id"].clone(),
                    Err(f) => { log::warn!("Telegram didn't do it: {} {}", f.code, if f.message.contains(' ') { "" } else { &f.message }); voice.say(Said::Did(n, f.for_good())); return; }
                }
            }
            voice.say(Said::Did(n, true));
        });
    }

    fn about(&self, chat: i64) {
        let Some(c) = self.chats.get(&chat) else { return };
        let (td, voice, sort, me) = (self.td.clone(), self.voice.clone(), c.sort, self.me);
        let count = self.groups.get(&chat).map(|g| g.count);
        tokio::spawn(async move {
            let people = |v: &Value| list(v).iter().map(|m| {
                let who = int(&m["member_id"]["user_id"]).max(int(&m["member_id"]["chat_id"]));
                (if who == me { String::new() } else { key(who) }, matches!(kind(&m["status"]), "chatMemberStatusCreator" | "chatMemberStatusAdministrator"))
            }).collect::<Vec<_>>();
            let mut f = Facts { key: key(chat), group: !matches!(sort, Sort::Person(_)), ..Facts::default() };
            match sort {
                Sort::Person(user_id) => { let Ok(v) = td.call(json!({"@type": "getUserFullInfo", "user_id": user_id})).await else { return }; f.about = Some(said(&v["bio"])); f.callable = Some(is(&v["can_be_called"])); }
                Sort::Basic(g) => { let Ok(v) = td.call(json!({"@type": "getBasicGroupFullInfo", "basic_group_id": g})).await else { return }; f.about = Some(words(&v["description"]).into()); f.members = Some(people(&v["members"])); }
                Sort::Super(g) => {
                    let Ok(v) = td.call(json!({"@type": "getSupergroupFullInfo", "supergroup_id": g})).await else { return };
                    f.about = Some(words(&v["description"]).into());
                    if is(&v["can_get_members"]) && let Ok(m) = td.call(json!({"@type": "getSupergroupMembers", "supergroup_id": g, "offset": 0, "limit": MEMBERS})).await { f.members = Some(people(&m["members"])); }
                    f.count = Some(int(&v["member_count"])).filter(|n| *n > 0).or(count);
                }
            }
            voice.say(Said::Chat(Box::new(f)));
        });
    }
}

impl Chat {
    fn placed(&mut self, p: &Value) {
        let which = match kind(&p["list"]) { "chatListMain" => 0, "chatListArchive" => 1, _ => return };
        self.places[which] = (int(&p["order"]), is(&p["is_pinned"]));
    }
    fn settle(&mut self, v: &Value) { self.settings = v.clone(); self.muted = mute(int(&v["mute_for"])); }
}

fn name(v: &Value) -> String { format!("{} {}", words(&v["first_name"]), words(&v["last_name"])).trim().to_string() }
fn place(v: &Value) -> (f64, f64) { (v["latitude"].as_f64().unwrap_or(0.0), v["longitude"].as_f64().unwrap_or(0.0)) }
fn size(f: &Value) -> i64 { let n = int(&f["size"]); if n > 0 { n } else { int(&f["expected_size"]) } }

fn way(v: &Value) -> Way {
    match kind(v) {
        "authenticationCodeTypeTelegramMessage" => Way::App,
        "authenticationCodeTypeSms" | "authenticationCodeTypeSmsWord" | "authenticationCodeTypeSmsPhrase" => Way::Text,
        // The last digits of the number that calls are the code.
        "authenticationCodeTypeCall" | "authenticationCodeTypeMissedCall" => Way::Call,
        _ => Way::None,
    }
}

fn reactions(info: &Value) -> Vec<(String, i64, bool)> {
    list(&info["reactions"]["reactions"]).iter().map(|r| {
        let t = &r["type"];
        // The others are pictures of somebody's own.
        (if kind(t) == "reactionTypeEmoji" { words(&t["emoji"]).to_string() } else { "⭐".into() }, int(&r["total_count"]), is(&r["is_chosen"]))
    }).collect()
}

/// The file of a message, or a smaller picture of it
fn file(c: &Value, small: bool) -> Option<&Value> {
    let still = |v: &'_ Value| matches!(kind(&v["thumbnail"]["format"]), "thumbnailFormatJpeg" | "thumbnailFormatPng" | "thumbnailFormatWebp");
    let (v, large) = match kind(c) {
        "messagePhoto" => {
            let sizes = || list(&c["photo"]["sizes"]).iter().filter(|s| !s["photo"].is_null());
            let side = |s: &&Value| int(&s["width"]).max(int(&s["height"]));
            let found = if small { sizes().filter(|s| side(s) >= 160).min_by_key(side).filter(|s| side(s) <= 480) } else { sizes().filter(|s| side(s) <= 1280).max_by_key(side).or_else(|| sizes().last()) };
            return found.map(|s| &s["photo"]);
        }
        "messageVideo" => {
            // Large films have smaller ones beside them, and this screen is small.
            let other = list(&c["alternative_videos"]).iter().filter(|a| words(&a["codec"]) == "h264" && int(&a["height"]).min(int(&a["width"])) >= 240).min_by_key(|a| int(&a["height"]) * int(&a["width"]));
            (&c["video"], other.map_or(&c["video"]["video"], |a| &a["video"]))
        }
        "messageAnimation" => (&c["animation"], &c["animation"]["animation"]),
        "messageVideoNote" => (&c["video_note"], &c["video_note"]["video"]),
        // One that moves is a drawing in a form that nothing here can read, but it has a still one.
        "messageSticker" => { let s = &c["sticker"]; let plain = kind(&s["format"]) == "stickerFormatWebp"; if plain { if small { return None; } (s, &s["sticker"]) } else { (s, &s["thumbnail"]["file"]) } }
        "messageVoiceNote" => (&Value::Null, &c["voice_note"]["voice"]),
        "messageAudio" => (&Value::Null, &c["audio"]["audio"]),
        "messageDocument" => (&Value::Null, &c["document"]["document"]),
        _ => return None,
    };
    Some(if small { if !still(v) { return None; } &v["thumbnail"]["file"] } else { large }).filter(|f| f.is_object())
}

/// The first picture of a film. Telegram takes it from a file, which goes when the service starts again.
fn first(o: &Out) -> Value {
    let path = o.file.with_extension("jpg");
    match crate::picture::read(&o.preview, None) {
        Some(p) if std::fs::write(&path, &o.preview).is_ok() => json!({"@type": "inputThumbnail", "thumbnail": {"@type": "inputFileLocal", "path": path}, "width": p.w, "height": p.h}),
        _ => Value::Null,
    }
}

fn outgoing(o: &Out) -> Value {
    let here = json!({"@type": "inputFileLocal", "path": o.file});
    let (w, h) = o.size;
    match o.kind {
        Kind::Photo => json!({"@type": "inputMessagePhoto", "photo": {"@type": "inputPhoto", "photo": here, "width": w, "height": h}, "caption": plain(&o.text)}),
        Kind::Video => json!({"@type": "inputMessageVideo", "video": {"@type": "inputVideo", "video": here, "thumbnail": first(o), "duration": o.seconds, "width": w, "height": h, "supports_streaming": true}, "caption": plain(&o.text)}),
        Kind::Gif => json!({"@type": "inputMessageAnimation", "animation": {"@type": "inputAnimation", "animation": here, "thumbnail": first(o), "duration": o.seconds, "width": w, "height": h}, "caption": plain(&o.text)}),
        Kind::Sticker => json!({"@type": "inputMessageSticker", "sticker": {"@type": "inputSticker", "sticker": here, "width": w, "height": h}}),
        Kind::Voice => json!({"@type": "inputMessageVoiceNote", "voice_note": {"@type": "inputVoiceNote", "voice_note": here, "duration": o.seconds, "waveform": BASE64_STANDARD.encode(waves(&o.bars))}, "caption": plain(&o.text)}),
        Kind::Sound => json!({"@type": "inputMessageAudio", "audio": {"@type": "inputAudio", "audio": here, "duration": o.seconds, "title": o.name}, "caption": plain(&o.text)}),
        Kind::File => json!({"@type": "inputMessageDocument", "document": {"@type": "inputDocument", "document": here}, "caption": plain(&o.text)}),
        Kind::Place => json!({"@type": "inputMessageLocation", "location": {"@type": "location", "latitude": o.place.0, "longitude": o.place.1}}),
        Kind::Person => { let (first, last) = o.text.split_once(' ').unwrap_or((&o.text, "")); json!({"@type": "inputMessageContact", "contact": {"@type": "contact", "phone_number": o.name, "first_name": first, "last_name": last}}) }
        _ => json!({"@type": "inputMessageText", "text": plain(&o.text), "clear_draft": true}),
    }
}

/// A voice's hundred bars with five bits for each
fn waves(bars: &[u8]) -> Vec<u8> {
    if bars.is_empty() { return vec![]; }
    let mut out = vec![0u8; 63];
    for i in 0..100 {
        let v = (bars[i * bars.len() / 100].min(100) as u16 * 31 / 100) << (i * 5 % 8);
        out[i * 5 / 8] |= v as u8;
        if let Some(next) = out.get_mut(i * 5 / 8 + 1) { *next |= (v >> 8) as u8; }
    }
    out
}

async fn fetch(td: &Td, at: &Ref, small: bool, to: &Path, most: u64) -> Got {
    let load = async {
        let m = td.call(json!({"@type": "getMessage", "chat_id": id(&at.chat), "message_id": at.wid.parse::<i64>().unwrap_or(0)})).await?;
        let Some(f) = file(&m["content"], small) else { return Ok(Got::Gone) };
        if size(f) as u64 > most { return Ok(Got::NoRoom); }
        load(td, int(&f["id"]), if small { 20 } else { 10 }, to).await
    };
    match tokio::time::timeout(Duration::from_secs(1200), load).await {
        Ok(Ok(got)) => got,
        Ok(Err(Fault { code, message })) => { log::warn!("A file didn't come: {code}"); if code == 404 || (code == 400 && !message.contains("cancel")) { Got::Gone } else { Got::NoAnswer } }
        Err(_) => Got::NoAnswer,
    }
}

async fn load(td: &Td, file: i64, priority: i64, to: &Path) -> Result<Got, Fault> {
    let f = td.call(json!({"@type": "downloadFile", "file_id": file, "priority": priority, "synchronous": true})).await?;
    let path = PathBuf::from(words(&f["local"]["path"]));
    if !is(&f["local"]["is_downloading_completed"]) { return Ok(Got::NoAnswer); }
    // The service keeps its own, so Telegram's library can forget it.
    let _ = std::fs::remove_file(to);
    let done = std::fs::hard_link(&path, to).is_ok() || std::fs::copy(&path, to).is_ok();
    if done { use std::os::unix::fs::PermissionsExt; let _ = std::fs::set_permissions(to, std::fs::Permissions::from_mode(0o640)); }
    td.say(json!({"@type": "deleteFile", "file_id": file}));
    Ok(if done { Got::All } else { Got::NoRoom })
}

/// Telegram has a robot that knows short films. It isn't told for whom they are.
async fn films(td: &Td, bot: &str, about: &str) -> Option<Vec<Film>> {
    let look = async {
        let chat = td.call(json!({"@type": "searchPublicChat", "username": bot})).await?;
        td.call(json!({"@type": "getInlineQueryResults", "bot_user_id": chat["type"]["user_id"], "chat_id": 0, "query": about, "offset": ""})).await
    };
    let found = match tokio::time::timeout(Duration::from_secs(20), look).await { Ok(Ok(v)) => v, Ok(Err(f)) => { log::warn!("No films: {}", f.code); return None; } Err(_) => return None };
    Some(list(&found["results"]).iter().filter(|r| kind(r) == "inlineQueryResultAnimation").filter_map(|r| {
        let (a, small) = (&r["animation"], &r["animation"]["thumbnail"]);
        let (file, moves) = (int(&a["animation"]["id"]), kind(&small["format"]) == "thumbnailFormatMpeg4");
        (file != 0 && words(&a["mime_type"]) == "video/mp4").then(|| Film { size: (int(&a["width"]), int(&a["height"])), seconds: int(&a["duration"]), bytes: size(&a["animation"]), small: if moves { int(&small["file"]["id"]) } else { file }, file })
    }).collect())
}

async fn user(td: &Td, number: &str) -> Result<Option<i64>, ()> {
    match tokio::time::timeout(Duration::from_secs(20), td.call(json!({"@type": "searchUserByPhoneNumber", "phone_number": number}))).await {
        Ok(Ok(u)) => Ok(Some(int(&u["id"]))),
        Ok(Err(f)) if f.code == 404 || f.code == 400 => Ok(None),
        _ => Err(()),
    }
}
async fn find(td: &Td, number: &str) -> Result<Option<String>, ()> {
    let Some(user_id) = user(td, number).await? else { return Ok(None) };
    let chat = td.call(json!({"@type": "createPrivateChat", "user_id": user_id, "force": false})).await.map_err(|_| ())?;
    Ok(Some(key(int(&chat["id"]))))
}
async fn make_group(td: &Td, name: &str, numbers: &[String]) -> Result<Option<String>, ()> {
    let mut ids = vec![];
    for n in numbers { ids.extend(user(td, n).await?); }
    if ids.is_empty() { return Ok(None); }
    let made = td.call(json!({"@type": "createNewBasicGroupChat", "user_ids": ids, "title": name})).await.map_err(|f| log::warn!("No group: {}", f.code))?;
    Ok(Some(key(int(&made["chat_id"]))))
}

#[cfg(test)]
#[path = "telegram-test.rs"]
mod tests;
