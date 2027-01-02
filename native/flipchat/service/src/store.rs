// The chats of both networks, as the screens read them. Only this service writes.
// Each network keeps its keys in files of its own, which the screens can't read.
use crate::net::{Facts, Mark, Net};
use rusqlite::{Connection, OptionalExtension, Result, Row, params};
use std::path::Path;

/// As in flipchat.h
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default)]
#[repr(i64)]
pub enum Kind { #[default] Words, Photo, Video, Sticker, Voice, Sound, File, Place, Person, Poll, Gif, Call, News, Deleted, Unknown }
#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Debug, Default)]
#[repr(i64)]
pub enum State { #[default] Received, Sending, Sent, Delivered, Read, Failed }
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
#[repr(i64)]
pub enum File { NotHere, Coming, Here, Lost }

impl Kind {
    pub fn of(n: i64) -> Kind {
        use Kind::*;
        [Words, Photo, Video, Sticker, Voice, Sound, File, Place, Person, Poll, Gif, Call, News, Deleted, Unknown].get(n as usize).copied().unwrap_or(Unknown)
    }
    /// Has a file that can be loaded.
    pub fn has_file(self) -> bool { matches!(self, Kind::Photo | Kind::Video | Kind::Gif | Kind::Sticker | Kind::Voice | Kind::Sound | Kind::File) }
    /// Has a small picture.
    pub fn seen(self) -> bool { matches!(self, Kind::Photo | Kind::Video | Kind::Gif | Kind::Sticker) }
    pub fn moves(self) -> bool { matches!(self, Kind::Video | Kind::Gif) }
}

#[derive(Clone, Default, Debug)]
pub struct Quote { pub wid: String, pub sender: String, pub kind: Kind, pub text: String }

/// A message on its way into the records. Sender is empty for the owner's own.
#[derive(Clone, Default, Debug)]
pub struct New {
    pub wid: String,               // the network's own name for it
    pub sender: String,
    pub order: i64,                // its place in the chat
    pub at: i64,
    pub kind: Kind,
    pub state: State,
    pub text: String,
    pub forwarded: bool, pub edited: bool, pub heard: bool,
    pub once: bool,                // for one look
    pub video: bool,               // of a call
    pub quote: Option<Quote>,
    pub seconds: i64,
    pub bytes: i64,
    pub size: (i64, i64),          // of its small picture
    pub name: String,              // of a file, or a person's number
    pub place: (f64, f64),
    pub source: Vec<u8>,           // how the network finds its file
    pub preview: Vec<u8>,          // a tiny picture that came inside the message
    pub small: bool,               // whether there's a smaller picture to load
    pub options: Vec<(String, i64, bool)>, // of a poll, with its votes, and whether the owner's is one
    pub reactions: Vec<(String, i64, bool)>,
    pub many: bool,
    pub counts: bool,              // makes the chat unread
    pub mentions: bool,            // the owner
    pub vanish: i64,               // seconds after it was read
}

pub struct Message {
    pub id: i64, pub chat: i64, pub key: String, pub wid: String, pub sender: String, pub at: i64,
    pub kind: Kind, pub state: State, pub text: String, pub file: i64, pub source: Vec<u8>, pub preview: Vec<u8>, pub small: bool,
    pub quote: Option<String>, pub name: String, pub seconds: i64, pub width: i64, pub height: i64, pub bytes: i64, pub once: bool,
    pub place: (f64, f64), pub forwarded: bool, pub origin: String,
}

#[derive(Default, Clone, Debug)]
pub struct Chat {
    pub id: i64, pub key: String, pub group: bool, pub archived: bool, pub muted: i64,
    pub unread: i64, pub vanish: i64, pub title: String, pub blocked: bool, pub window: i64,
}
impl Chat { pub fn net(&self) -> Net { Net::of(&self.key) } }

pub struct Store { db: Connection }

const VERSION: i64 = 1;
const TABLES: &str = "
CREATE TABLE chat(
  id INTEGER PRIMARY KEY, key TEXT NOT NULL UNIQUE, net INTEGER NOT NULL, grp INTEGER NOT NULL DEFAULT 0, name TEXT NOT NULL DEFAULT '',
  at INTEGER NOT NULL DEFAULT 0, archived INTEGER NOT NULL DEFAULT 0, pinned INTEGER NOT NULL DEFAULT 0,
  muted INTEGER NOT NULL DEFAULT 0, unread INTEGER NOT NULL DEFAULT 0, mentioned INTEGER NOT NULL DEFAULT 0,
  closed INTEGER NOT NULL DEFAULT 0, admin INTEGER NOT NULL DEFAULT 0, may_add INTEGER NOT NULL DEFAULT 0, may_name INTEGER NOT NULL DEFAULT 0,
  callable INTEGER NOT NULL DEFAULT 0, vanish INTEGER NOT NULL DEFAULT 0, blocked INTEGER NOT NULL DEFAULT 0, gone INTEGER NOT NULL DEFAULT 0,
  people INTEGER NOT NULL DEFAULT 0, window INTEGER NOT NULL DEFAULT 0, older INTEGER NOT NULL DEFAULT 0,
  draft TEXT NOT NULL DEFAULT '', about TEXT NOT NULL DEFAULT '', safety TEXT NOT NULL DEFAULT '');
CREATE TABLE person(id INTEGER PRIMARY KEY, key TEXT NOT NULL UNIQUE, number TEXT NOT NULL DEFAULT '', name TEXT NOT NULL DEFAULT '');
CREATE INDEX person_number ON person(number) WHERE number <> '';
CREATE TABLE alias(other TEXT PRIMARY KEY, key TEXT NOT NULL);
CREATE TABLE member(chat INTEGER NOT NULL, who TEXT NOT NULL, admin INTEGER NOT NULL DEFAULT 0, PRIMARY KEY(chat, who));
CREATE TABLE message(
  id INTEGER PRIMARY KEY AUTOINCREMENT, chat INTEGER NOT NULL, wid TEXT NOT NULL, sender TEXT NOT NULL, rank INTEGER NOT NULL, at INTEGER NOT NULL,
  kind INTEGER NOT NULL, state INTEGER NOT NULL, text TEXT NOT NULL DEFAULT '', starred INTEGER NOT NULL DEFAULT 0,
  edited INTEGER NOT NULL DEFAULT 0, forwarded INTEGER NOT NULL DEFAULT 0, heard INTEGER NOT NULL DEFAULT 0, once INTEGER NOT NULL DEFAULT 0,
  video INTEGER NOT NULL DEFAULT 0, quote TEXT, quote_sender TEXT, quote_kind INTEGER, quote_text TEXT, seconds INTEGER NOT NULL DEFAULT 0,
  bytes INTEGER NOT NULL DEFAULT 0, width INTEGER NOT NULL DEFAULT 0, height INTEGER NOT NULL DEFAULT 0,
  file INTEGER NOT NULL DEFAULT 0, name TEXT NOT NULL DEFAULT '', latitude REAL, longitude REAL, many INTEGER NOT NULL DEFAULT 0,
  source BLOB, preview BLOB, small INTEGER NOT NULL DEFAULT 0, origin TEXT NOT NULL DEFAULT '',
  vanish INTEGER NOT NULL DEFAULT 0, ends INTEGER NOT NULL DEFAULT 0, UNIQUE(chat, wid, sender));
CREATE INDEX message_order ON message(chat, rank, id);
CREATE INDEX message_waiting ON message(id) WHERE state = 1;
CREATE INDEX message_starred ON message(at) WHERE starred;
CREATE INDEX message_ends ON message(ends) WHERE ends <> 0;
CREATE TABLE version(wid TEXT NOT NULL, message INTEGER NOT NULL, PRIMARY KEY(wid, message));
CREATE TABLE reaction(message INTEGER NOT NULL, who TEXT NOT NULL, emoji TEXT NOT NULL, count INTEGER NOT NULL DEFAULT 1, at INTEGER NOT NULL, PRIMARY KEY(message, who));
CREATE TABLE receipt(message INTEGER NOT NULL, who TEXT NOT NULL, state INTEGER NOT NULL, PRIMARY KEY(message, who));
CREATE TABLE answer(message INTEGER NOT NULL, n INTEGER NOT NULL, text TEXT NOT NULL, votes INTEGER NOT NULL DEFAULT 0, mine INTEGER NOT NULL DEFAULT 0, PRIMARY KEY(message, n));
CREATE TABLE vote(message INTEGER NOT NULL, who TEXT NOT NULL, options INTEGER NOT NULL, at INTEGER NOT NULL, PRIMARY KEY(message, who));
CREATE TABLE todo(id INTEGER PRIMARY KEY AUTOINCREMENT, net INTEGER NOT NULL, words TEXT NOT NULL, tries INTEGER NOT NULL DEFAULT 0);
CREATE TABLE choice(name INTEGER PRIMARY KEY, value INTEGER NOT NULL);
CREATE TRIGGER message_gone AFTER DELETE ON message BEGIN
  DELETE FROM reaction WHERE message = old.id; DELETE FROM receipt WHERE message = old.id;
  DELETE FROM answer WHERE message = old.id; DELETE FROM vote WHERE message = old.id; DELETE FROM version WHERE message = old.id;
END;
CREATE TRIGGER chat_gone AFTER DELETE ON chat BEGIN
  DELETE FROM message WHERE chat = old.id; DELETE FROM member WHERE chat = old.id;
END;
";

const CHAT: &str = "SELECT c.id, c.key, c.grp, c.archived, c.muted, c.unread, c.vanish, c.blocked,
  CASE WHEN c.grp THEN c.name WHEN p.name <> '' THEN p.name ELSE coalesce(p.number, c.name) END, c.window
  FROM chat c LEFT JOIN person p ON p.key = c.key ";
fn chat_of(r: &Row) -> Result<Chat> {
    Ok(Chat { id: r.get(0)?, key: r.get(1)?, group: r.get(2)?, archived: r.get(3)?, muted: r.get(4)?,
              unread: r.get(5)?, vanish: r.get(6)?, blocked: r.get(7)?, title: r.get(8)?, window: r.get(9)? })
}

const MESSAGE: &str = "SELECT m.id, m.chat, c.key, m.wid, m.sender, m.at, m.kind, m.state, m.text, m.file, m.source, m.preview, m.small, m.quote, m.name,
  m.seconds, m.width, m.height, m.bytes, m.once, m.latitude, m.longitude, m.forwarded, m.origin FROM message m JOIN chat c ON c.id = m.chat ";
fn message_of(r: &Row) -> Result<Message> {
    let state = [State::Received, State::Sending, State::Sent, State::Delivered, State::Read, State::Failed];
    let blob = |i| r.get::<_, Option<Vec<u8>>>(i).map(Option::unwrap_or_default);
    let real = |i| r.get::<_, Option<f64>>(i).map(Option::unwrap_or_default);
    Ok(Message { id: r.get(0)?, chat: r.get(1)?, key: r.get(2)?, wid: r.get(3)?, sender: r.get(4)?, at: r.get(5)?, kind: Kind::of(r.get(6)?),
                 state: state.get(r.get::<_, i64>(7)? as usize).copied().unwrap_or_default(), text: r.get(8)?, file: r.get(9)?,
                 source: blob(10)?, preview: blob(11)?, small: r.get(12)?, quote: r.get(13)?, name: r.get(14)?, seconds: r.get(15)?, width: r.get(16)?,
                 height: r.get(17)?, bytes: r.get(18)?, once: r.get(19)?, place: (real(20)?, real(21)?), forwarded: r.get(22)?, origin: r.get(23)? })
}

fn now() -> i64 { crate::app::now() }

impl Store {
    pub fn open(path: &Path) -> Result<Store> {
        let db = Connection::open(path)?;
        // The screens only read, so the journal has to be gone after each change.
        db.execute_batch("PRAGMA journal_mode = TRUNCATE; PRAGMA synchronous = NORMAL; PRAGMA busy_timeout = 2000; PRAGMA cache_size = -1024; PRAGMA recursive_triggers = ON;")?;
        let was: i64 = db.query_row("PRAGMA user_version", [], |r| r.get(0))?;
        if was == 0 {
            db.execute_batch(&format!("BEGIN; {TABLES} PRAGMA user_version = {VERSION}; COMMIT;"))?;
        } else if was > VERSION {
            // From a newer version that was taken back. It knows what it did.
            return Err(rusqlite::Error::InvalidQuery);
        }
        // What was being loaded when the phone went off
        db.execute("UPDATE message SET file = 0 WHERE file = 1", [])?;
        Ok(Store { db })
    }

    /// Everything in it happens, or nothing.
    pub fn all<T>(&self, work: impl FnOnce(&Store) -> Result<T>) -> Result<T> {
        if !self.db.is_autocommit() { return work(self); }
        self.db.execute_batch("BEGIN IMMEDIATE")?;
        let done = work(self);
        self.db.execute_batch(if done.is_ok() { "COMMIT" } else { "ROLLBACK" })?;
        done
    }

    /// Many changes at once, since each one by itself waits for the flash memory.
    pub fn begin(&self) -> Result<()> { if self.db.is_autocommit() { self.db.execute_batch("BEGIN IMMEDIATE") } else { Ok(()) } }
    pub fn commit(&self) -> Result<()> { if self.db.is_autocommit() { Ok(()) } else { self.db.execute_batch("COMMIT") } }
    pub fn give_up(&self) { if !self.db.is_autocommit() { let _ = self.db.execute_batch("ROLLBACK"); } }
    pub fn changes(&self) -> i64 { self.db.query_row("SELECT total_changes()", [], |r| r.get(0)).unwrap_or(0) }

    /// As if this phone had never joined. Only the owner's choices stay. Says which messages went.
    pub fn wipe(&self, net: Net) -> Result<Vec<i64>> {
        self.all(|s| {
            let n = net as i64;
            let ids = s.ids("SELECT m.id FROM message m JOIN chat c ON c.id = m.chat WHERE c.net = ?", [n])?;
            s.db.execute("DELETE FROM chat WHERE net = ?", [n])?;
            let like = if net == Net::Telegram { "key LIKE 't:%'" } else { "key NOT LIKE 't:%'" };
            s.db.execute_batch(&format!("DELETE FROM person WHERE {like}; DELETE FROM alias WHERE {like}; DELETE FROM todo WHERE net = {n}; DELETE FROM choice WHERE name = {};", 100 + n))?;
            Ok(ids)
        })
    }
    /// What was deleted stays in the file until then. It can't be done among other changes.
    pub fn vacuum(&self) -> Result<()> { self.db.execute_batch("VACUUM") }

    fn ids(&self, sql: &str, with: impl rusqlite::Params) -> Result<Vec<i64>> { self.db.prepare_cached(sql)?.query_map(with, |r| r.get(0))?.collect() }

    // --- who is who ---

    /// Signal knows some people by two addresses. The records use one of them.
    pub fn same(&self, key: &str) -> Result<String> {
        if !key.starts_with("s:") { return Ok(key.into()); }
        Ok(self.db.prepare_cached("SELECT key FROM alias WHERE other = ?")?.query_row([key], |r| r.get(0)).optional()?.unwrap_or_else(|| key.into()))
    }

    /// Two addresses are one person.
    pub fn learn(&self, other: &str, key: &str) -> Result<()> {
        if other.is_empty() || key.is_empty() || other == key || self.same(other)? == key { return Ok(()); }
        self.all(|s| {
            let (from, to) = (s.find(other)?, s.find(key)?);
            s.db.execute("INSERT OR REPLACE INTO alias VALUES(?, ?)", [other, key])?;
            let old: Option<(String, String)> = s.db.query_row("SELECT name, number FROM person WHERE key = ?", [other], |r| Ok((r.get(0)?, r.get(1)?))).optional()?;
            if let Some((name, number)) = old { s.person(key, "", &number)?; s.db.execute("UPDATE person SET name = ?2 WHERE key = ?1 AND name = ''", [key, &name])?; }
            s.db.execute("DELETE FROM person WHERE key = ?", [other])?;
            for (table, field) in [("message", "sender"), ("message", "quote_sender"), ("member", "who"), ("reaction", "who"), ("receipt", "who"), ("vote", "who")] {
                s.db.execute(&format!("UPDATE OR REPLACE {table} SET {field} = ?2 WHERE {field} = ?1"), [other, key])?;
            }
            match (from, to) {
                (Some(from), None) => { s.db.execute("UPDATE chat SET key = ? WHERE id = ?", params![key, from])?; }
                (Some(from), Some(to)) => {
                    s.db.execute("UPDATE OR IGNORE message SET chat = ? WHERE chat = ?", [to, from])?;
                    s.db.execute("UPDATE chat SET unread = unread + (SELECT unread FROM chat WHERE id = ?1), at = max(at, (SELECT at FROM chat WHERE id = ?1)) WHERE id = ?2", [from, to])?;
                    s.db.execute("DELETE FROM chat WHERE id = ?", [from])?;
                }
                _ => {}
            }
            Ok(())
        })
    }

    /// What is known of somebody. Empty parts change nothing.
    pub fn person(&self, key: &str, name: &str, number: &str) -> Result<bool> {
        let key = self.same(key)?;
        if key.is_empty() { return Ok(false); }
        Ok(self.db.prepare_cached("INSERT INTO person(key, name, number) VALUES(?1, ?2, ?3) ON CONFLICT DO UPDATE SET
            name = CASE WHEN ?2 <> '' THEN ?2 ELSE name END, number = CASE WHEN ?3 <> '' THEN ?3 ELSE number END
            WHERE (?2 <> '' AND name <> ?2) OR (?3 <> '' AND number <> ?3)")?.execute([&key, name, number])? > 0)
    }

    // --- chats ---

    pub fn find(&self, key: &str) -> Result<Option<i64>> {
        self.db.prepare_cached("SELECT id FROM chat WHERE key = ?")?.query_row([self.same(key)?], |r| r.get(0)).optional()
    }
    /// The chat with whoever has this number
    pub fn with_number(&self, net: Net, number: &str) -> Result<Option<i64>> {
        self.db.prepare_cached("SELECT c.id FROM person p JOIN chat c ON c.key = p.key WHERE p.number = ? AND c.net = ?")?.query_row(params![number, net as i64], |r| r.get(0)).optional()
    }
    pub fn chat(&self, key: &str, group: bool) -> Result<i64> {
        if let Some(id) = self.find(key)? { return Ok(id); }
        let key = self.same(key)?;
        if !group { self.person(&key, "", "")?; }
        self.db.execute("INSERT INTO chat(key, net, grp) VALUES(?, ?, ?)", params![key, Net::of(&key) as i64, group])?;
        Ok(self.db.last_insert_rowid())
    }
    pub fn about(&self, id: i64) -> Result<Option<Chat>> { self.db.prepare_cached(&format!("{CHAT} WHERE c.id = ?"))?.query_row([id], chat_of).optional() }
    pub fn forget(&self, key: &str) -> Result<Vec<i64>> {
        let Some(id) = self.find(key)? else { return Ok(vec![]) };
        let ids = self.ids("SELECT id FROM message WHERE chat = ?", [id])?;
        self.db.execute("DELETE FROM chat WHERE id = ?", [id])?;
        Ok(ids)
    }

    /// What a network says about a chat
    pub fn facts(&self, f: &Facts) -> Result<i64> {
        self.all(|s| {
            let id = s.chat(&f.key, f.group)?;
            let put = |name: &str, value: &dyn rusqlite::ToSql| s.db.prepare_cached(&format!("UPDATE chat SET {name} = ?2 WHERE id = ?1 AND {name} IS NOT ?2"))?.execute(params![id, value]).map(|_| ());
            for (name, value) in [("name", &f.name), ("about", &f.about), ("safety", &f.safety)] { if let Some(v) = value { put(name, v)?; } }
            for (name, value) in [("pinned", f.pinned), ("muted", f.muted), ("unread", f.unread), ("vanish", f.vanish), ("people", f.count)] { if let Some(v) = value { put(name, &v)?; } }
            for (name, value) in [("archived", f.archived), ("mentioned", f.mentioned), ("closed", f.closed), ("admin", f.admin), ("may_add", f.may_add), ("may_name", f.may_name),
                                  ("callable", f.callable), ("blocked", f.blocked)] { if let Some(v) = value { put(name, &v)?; } }
            if f.at > 0 { put("at", &f.at)?; }
            if f.listed { put("gone", &false)?; }
            if let Some(people) = &f.members {
                s.db.execute("DELETE FROM member WHERE chat = ?", [id])?;
                for (who, admin) in people { s.db.prepare_cached("INSERT OR REPLACE INTO member VALUES(?, ?, ?)")?.execute(params![id, s.same(who)?, admin])?; s.person(who, "", "")?; }
                put("people", &(people.len() as i64))?;
            }
            Ok(id)
        })
    }
    /// It left the list, but it may come back.
    pub fn gone(&self, key: &str) -> Result<()> { self.db.execute("UPDATE chat SET gone = 1, pinned = 0 WHERE key = ?", [self.same(key)?]).map(|_| ()) }

    /// One field of a chat, or nothing if it was like that.
    pub fn set(&self, id: i64, field: Field, value: i64) -> Result<bool> {
        let name = field.name();
        Ok(self.db.execute(&format!("UPDATE chat SET {name} = ?2 WHERE id = ?1 AND {name} <> ?2"), [id, value])? > 0)
    }
    pub fn draft(&self, id: i64, text: &str) -> Result<()> { self.db.execute("UPDATE chat SET draft = ?2 WHERE id = ?1 AND draft <> ?2", params![id, text]).map(|_| ()) }
    pub fn is_admin(&self, chat: i64, who: &str) -> Result<bool> {
        Ok(self.db.query_row("SELECT admin FROM member WHERE chat = ? AND who = ?", params![chat, self.same(who)?], |r| r.get(0)).optional()?.unwrap_or(false))
    }
    pub fn member_count(&self, chat: i64) -> Result<i64> { self.db.query_row("SELECT count(*) FROM member WHERE chat = ?", [chat], |r| r.get(0)) }

    /// The ones that the owner hasn't seen, as (sender, wid), and forgets them. Those that
    /// disappear begin to do so.
    pub fn read(&self, chat: i64) -> Result<Vec<(String, String)>> {
        self.all(|s| {
            let count: i64 = s.db.query_row("SELECT max(unread, 0) FROM chat WHERE id = ?", [chat], |r| r.get(0)).optional()?.unwrap_or(0);
            let list = s.db.prepare_cached("SELECT sender, wid FROM message WHERE chat = ? AND state = 0 AND sender <> '' AND kind <> 12 ORDER BY rank DESC, id DESC LIMIT ?")?
                .query_map([chat, count], |r| Ok((r.get(0)?, r.get(1)?)))?.collect::<Result<Vec<_>>>()?;
            s.db.execute("UPDATE chat SET unread = 0, mentioned = 0 WHERE id = ? AND (unread <> 0 OR mentioned)", [chat])?;
            s.db.execute("UPDATE message SET ends = ?2 + vanish WHERE chat = ?1 AND vanish > 0 AND ends = 0 AND state = 0", [chat, now()])?;
            Ok(list)
        })
    }
    /// Messages whose time is over
    pub fn over(&self, now: i64) -> Result<Vec<i64>> { self.ids("SELECT id FROM message WHERE ends <> 0 AND ends <= ?", [now]) }
    pub fn next_end(&self) -> Result<Option<i64>> { self.db.query_row("SELECT min(ends) FROM message WHERE ends <> 0", [], |r| r.get(0)) }

    pub fn clear(&self, chat: i64) -> Result<Vec<i64>> {
        self.all(|s| {
            let ids = s.ids("SELECT id FROM message WHERE chat = ?", [chat])?;
            s.db.execute("DELETE FROM message WHERE chat = ?", [chat])?;
            s.db.execute("UPDATE chat SET unread = 0, mentioned = 0, gone = 1 WHERE id = ?", [chat])?;
            s.settle(chat)?;
            Ok(ids)
        })
    }
    fn settle(&self, chat: i64) -> Result<()> { self.db.execute("UPDATE chat SET at = coalesce((SELECT max(at) FROM message WHERE chat = ?1), 0) WHERE id = ?1", [chat]).map(|_| ()) }

    // --- messages ---

    /// None if it was known already. It comes again after a power cut, and with the history.
    pub fn add(&self, chat: i64, m: &New) -> Result<Option<i64>> {
        self.all(|s| {
            let sender = s.same(&m.sender)?;
            if !sender.is_empty() { s.person(&sender, "", "")?; }
            let q = m.quote.as_ref();
            // Telegram only says which one it answers. Often it's here.
            let known = match q { Some(q) if q.text.is_empty() && q.sender.is_empty() => s.quote_of(chat, &q.wid)?, _ => None };
            let q = known.as_ref().or(q);
            let quote_sender = q.map(|q| s.same(&q.sender)).transpose()?;
            let n = s.db.prepare_cached("INSERT OR IGNORE INTO message(chat, wid, sender, rank, at, kind, state, text, forwarded, edited, heard, once, video, quote, quote_sender,
                quote_kind, quote_text, seconds, bytes, width, height, name, latitude, longitude, many, source, preview, small, vanish)
                VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14, ?15, ?16, ?17, ?18, ?19, ?20, ?21, ?22, ?23, ?24, ?25, ?26, ?27, ?28, ?29)")?
                .execute(params![chat, m.wid, sender, m.order, m.at, m.kind as i64, m.state as i64, m.text, m.forwarded, m.edited, m.heard, m.once, m.video, q.map(|q| &q.wid), quote_sender,
                    q.map(|q| q.kind as i64), q.map(|q| &q.text), m.seconds, m.bytes, m.size.0, m.size.1, m.name, (m.kind == Kind::Place).then_some(m.place.0), (m.kind == Kind::Place).then_some(m.place.1),
                    m.many, (!m.source.is_empty()).then_some(&m.source), (!m.preview.is_empty()).then_some(&m.preview), m.small, m.vanish])?;
            if n == 0 { return Ok(None); }
            let id = s.db.last_insert_rowid();
            s.votes(id, &m.options)?;
            s.reactions(id, &m.reactions)?;
            s.db.prepare_cached("UPDATE chat SET at = max(at, ?2), unread = max(unread, 0) + ?3, mentioned = mentioned OR ?4, gone = 0 WHERE id = ?1")?.execute(params![chat, m.at, m.counts, m.mentions])?;
            Ok(Some(id))
        })
    }

    fn quote_of(&self, chat: i64, wid: &str) -> Result<Option<Quote>> {
        let Some(id) = self.by_wid(chat, wid, None)? else { return Ok(None) };
        Ok(self.message(id)?.map(|m| Quote { wid: wid.into(), sender: m.sender, kind: m.kind, text: if m.kind == Kind::File { m.name } else { crate::read::quote(&m.text) } }))
    }
    pub fn quoted(&self, id: i64, q: &Quote) -> Result<()> {
        self.db.execute("UPDATE message SET quote_sender = ?2, quote_kind = ?3, quote_text = ?4 WHERE id = ?1 AND (quote_text IS NOT ?4 OR quote_sender IS NOT ?2)", params![id, self.same(&q.sender)?, q.kind as i64, q.text]).map(|_| ())
    }

    /// A piece of the past that Telegram keeps. Nothing is missing in it, so what it doesn't
    /// have was deleted, and the chat is shown from there on. Says which messages went.
    pub fn page(&self, chat: i64, list: &[New], newest: bool, before: i64, start: bool) -> Result<Vec<i64>> {
        self.all(|s| {
            let mut went = vec![];
            // The one in the list of chats, which is nothing new
            if let ([m], true) = (list, newest) && s.by_wid(chat, &m.wid, None)?.is_some() { s.renew(chat, m)?; return Ok(went); }
            if let (Some(from), Some(to)) = (list.iter().map(|m| m.order).min(), list.iter().map(|m| m.order).max()) {
                let to = if before > 0 { before - 1 } else { to };
                let window: i64 = s.db.query_row("SELECT window FROM chat WHERE id = ?", [chat], |r| r.get(0))?;
                let known = s.db.prepare_cached("SELECT id, wid FROM message WHERE chat = ? AND rank BETWEEN ? AND ? AND state NOT IN (1, 5)")?
                    .query_map([chat, from, to], |r| Ok((r.get::<_, i64>(0)?, r.get::<_, String>(1)?)))?.collect::<Result<Vec<_>>>()?;
                for (id, wid) in known { if !list.iter().any(|m| m.wid == wid) { s.db.execute("DELETE FROM message WHERE id = ?", [id])?; went.push(id); } }
                let (at, gone): (i64, bool) = s.db.query_row("SELECT at, gone FROM chat WHERE id = ?", [chat], |r| Ok((r.get(0)?, r.get(1)?)))?;
                for m in list { if s.add(chat, &New { counts: false, mentions: false, ..m.clone() })?.is_none() { s.renew(chat, m)?; } }
                s.db.execute("UPDATE chat SET window = ?2, at = max(?3, ?4), gone = ?5 WHERE id = ?1", params![chat, if newest { from } else { from.min(window) }, at, if newest { list.iter().map(|m| m.at).max().unwrap_or(0) } else { 0 }, gone])?;
            }
            // Nothing at all comes before the one that it was asked about.
            if start && before > 0 {
                let rest = s.ids("SELECT id FROM message WHERE chat = ? AND rank < ? AND state NOT IN (1, 5)", [chat, before])?;
                s.db.execute("DELETE FROM message WHERE chat = ? AND rank < ? AND state NOT IN (1, 5)", [chat, before])?;
                s.db.execute("UPDATE chat SET window = min(window, ?2) WHERE id = ?1", [chat, before])?;
                went.extend(rest);
            }
            s.db.execute("UPDATE chat SET older = ?2 WHERE id = ?1 AND older <> ?2", params![chat, !start])?;
            Ok(went)
        })
    }
    /// The same message, as it is now
    pub fn renew(&self, chat: i64, m: &New) -> Result<()> {
        let Some(id) = self.by_wid(chat, &m.wid, None)? else { return Ok(()) };
        self.db.prepare_cached("UPDATE message SET text = ?2, edited = ?3, heard = heard OR ?4, state = CASE WHEN state IN (1, 5) THEN state ELSE max(state, ?5) END, rank = ?6, kind = CASE WHEN kind = 13 THEN 13 ELSE ?7 END
            WHERE id = ?1")?.execute(params![id, m.text, m.edited, m.heard, m.state as i64, m.order, m.kind as i64])?;
        if !m.options.is_empty() { self.votes(id, &m.options)?; }
        self.reactions(id, &m.reactions)
    }

    pub fn message(&self, id: i64) -> Result<Option<Message>> { self.db.prepare_cached(&format!("{MESSAGE} WHERE m.id = ?"))?.query_row([id], message_of).optional() }
    /// By the network's own name for it, which may only be unique for one sender.
    pub fn by_wid(&self, chat: i64, wid: &str, sender: Option<&str>) -> Result<Option<i64>> {
        let sender = sender.map(|s| self.same(s)).transpose()?;
        self.db.prepare_cached("SELECT id FROM message WHERE chat = ?1 AND (?3 IS NULL OR sender = ?3) AND wid = ?2
            UNION ALL SELECT m.id FROM version v JOIN message m ON m.id = v.message WHERE v.wid = ?2 AND m.chat = ?1 AND (?3 IS NULL OR m.sender = ?3)")?.query_row(params![chat, wid, sender], |r| r.get(0)).optional()
    }
    /// Another name for it, since its words changed
    pub fn version(&self, id: i64, wid: &str) -> Result<()> { if wid.is_empty() { return Ok(()); } self.db.execute("INSERT OR IGNORE INTO version VALUES(?, ?)", params![wid, id]).map(|_| ()) }
    /// The highest place in a chat, which the next message goes behind.
    pub fn top(&self, chat: i64) -> Result<i64> { self.db.query_row("SELECT coalesce(max(rank), 0) FROM message WHERE chat = ?", [chat], |r| r.get(0)) }
    pub fn lowest(&self, chat: i64) -> Result<Option<Message>> {
        self.db.prepare(&format!("{MESSAGE} WHERE m.chat = ? AND m.rank >= c.window AND m.state NOT IN (1, 5) ORDER BY m.rank, m.id LIMIT 1"))?.query_row([chat], message_of).optional()
    }
    pub fn waiting(&self) -> Result<Vec<Message>> { self.db.prepare_cached(&format!("{MESSAGE} WHERE m.state = 1 ORDER BY m.id"))?.query_map([], message_of)?.collect() }

    pub fn state(&self, id: i64, state: State) -> Result<bool> {
        let was = match self.message(id)? { Some(m) => m.state, None => return Ok(false) };
        // It only gets better, except that one which waited can fail, and a failed one waits again.
        let may = match state { State::Failed => was == State::Sending, State::Sending => was == State::Failed, _ => was != State::Received && (was < state || was == State::Failed) };
        if may { self.db.execute("UPDATE message SET state = ?1, ends = CASE WHEN vanish > 0 AND ends = 0 AND ?1 = 2 THEN ?3 + vanish ELSE ends END WHERE id = ?2", [state as i64, id, now()])?; }
        Ok(may)
    }
    /// It has left, and this is what the network calls it from now on.
    pub fn sent(&self, id: i64, wid: &str, order: i64, at: i64, source: &[u8]) -> Result<bool> {
        self.db.execute("UPDATE OR REPLACE message SET wid = ?2, rank = ?3, at = CASE WHEN ?4 > 0 THEN ?4 ELSE at END, source = ?5, origin = '' WHERE id = ?1", params![id, wid, order, at, (!source.is_empty()).then_some(source)])?;
        self.state(id, State::Sent)
    }
    pub fn called(&self, id: i64, wid: &str) -> Result<()> { self.db.execute("UPDATE OR REPLACE message SET wid = ?2 WHERE id = ?1", params![id, wid]).map(|_| ()) }

    /// A receipt of one person. In a group it counts once everybody has sent one.
    pub fn receipt(&self, chat: i64, wid: &str, who: &str, state: State) -> Result<bool> {
        let Some(id) = self.by_wid(chat, wid, Some(""))? else { return Ok(false) };
        if !self.about(chat)?.is_some_and(|c| c.group) { return self.state(id, state); }
        self.db.prepare_cached("INSERT INTO receipt VALUES(?1, ?2, ?3) ON CONFLICT DO UPDATE SET state = max(state, ?3)")?.execute(params![id, self.same(who)?, state as i64])?;
        let others = self.db.query_row("SELECT count(*) FROM member WHERE chat = ? AND who <> ''", [chat], |r| r.get::<_, i64>(0))?.max(1);
        let have: i64 = self.db.query_row("SELECT count(*) FROM receipt WHERE message = ? AND state >= ?", [id, state as i64], |r| r.get(0))?;
        if have >= others { self.state(id, state) } else { Ok(false) }
    }
    /// The owner has written to them, so they aren't strangers.
    pub fn spoke(&self, chat: i64) -> Result<bool> { self.db.query_row("SELECT EXISTS(SELECT 1 FROM message WHERE chat = ? AND sender = '' AND kind <> 12 AND state <> 5)", [chat], |r| r.get(0)) }
    /// Somebody's own messages go by their time of sending, wherever they are.
    pub fn whose(&self, net: Net, wid: &str, sender: &str) -> Result<Option<i64>> {
        self.db.prepare_cached("SELECT m.chat FROM message m JOIN chat c ON c.id = m.chat WHERE m.wid = ? AND m.sender = ? AND c.net = ?")?
            .query_row(params![wid, self.same(sender)?, net as i64], |r| r.get(0)).optional()
    }
    pub fn read_until(&self, chat: i64, order: i64) -> Result<()> { self.db.execute("UPDATE message SET state = 4 WHERE chat = ? AND rank <= ? AND sender = '' AND state IN (2, 3)", [chat, order]).map(|_| ()) }

    pub fn edit(&self, id: i64, text: &str, shown: bool) -> Result<()> { self.db.execute("UPDATE message SET text = ?, edited = edited OR ? WHERE id = ?", params![text, shown, id]).map(|_| ()) }
    pub fn member(&self, chat: i64, person: i64) -> Result<Option<String>> {
        self.db.query_row("SELECT m.who FROM member m JOIN person p ON p.key = m.who WHERE m.chat = ? AND p.id = ?", [chat, person], |r| r.get(0)).optional()
    }
    /// Its author took it back. A line stays in its place.
    pub fn take_back(&self, id: i64) -> Result<()> {
        self.all(|s| {
            s.db.execute("UPDATE message SET kind = ?, text = '', name = '', source = NULL, preview = NULL, file = 0, width = 0, height = 0, starred = 0, quote = NULL,
                quote_sender = NULL, quote_text = NULL WHERE id = ?", [Kind::Deleted as i64, id])?;
            s.db.execute("DELETE FROM reaction WHERE message = ?", [id])?;
            Ok(())
        })
    }
    pub fn delete(&self, id: i64) -> Result<()> {
        let Some(m) = self.message(id)? else { return Ok(()) };
        self.all(|s| { s.db.execute("DELETE FROM message WHERE id = ?", [id])?; s.settle(m.chat) })
    }
    pub fn star(&self, id: i64, on: bool) -> Result<()> { self.db.execute("UPDATE message SET starred = ?2 WHERE id = ?1 AND starred <> ?2", params![id, on]).map(|_| ()) }
    pub fn heard(&self, id: i64) -> Result<bool> { Ok(self.db.execute("UPDATE message SET heard = 1 WHERE id = ? AND NOT heard", [id])? > 0) }

    /// An empty one takes it back. Says which one it was.
    pub fn react(&self, id: i64, who: &str, emoji: &str, at: i64) -> Result<String> {
        let who = self.same(who)?;
        let was: Option<String> = self.db.query_row("SELECT emoji FROM reaction WHERE message = ? AND who = ?", params![id, who], |r| r.get(0)).optional()?;
        if emoji.is_empty() { self.db.execute("DELETE FROM reaction WHERE message = ? AND who = ?", params![id, who])?; }
        else { self.db.execute("INSERT OR REPLACE INTO reaction(message, who, emoji, at) VALUES(?, ?, ?, ?)", params![id, who, emoji, at])?; }
        Ok(was.unwrap_or_default())
    }
    /// All of them at once, where only their number is known
    pub fn reactions(&self, id: i64, list: &[(String, i64, bool)]) -> Result<()> {
        self.db.prepare_cached("DELETE FROM reaction WHERE message = ?")?.execute([id])?;
        for (n, (emoji, count, mine)) in list.iter().enumerate() {
            let mut put = self.db.prepare_cached("INSERT OR REPLACE INTO reaction VALUES(?, ?, ?, ?, ?)")?;
            if *mine { put.execute(params![id, "", emoji, 1, n as i64])?; }
            if *count > *mine as i64 { put.execute(params![id, format!("#{n}"), emoji, count - *mine as i64, n as i64])?; }
        }
        Ok(())
    }

    fn votes(&self, id: i64, list: &[(String, i64, bool)]) -> Result<()> {
        for (n, (text, votes, mine)) in list.iter().enumerate() {
            self.db.prepare_cached("INSERT OR REPLACE INTO answer VALUES(?, ?, ?, ?, ?)")?.execute(params![id, n as i64, text, votes, mine])?;
        }
        Ok(())
    }
    /// How a poll stands
    pub fn count(&self, id: i64, list: &[(i64, bool)]) -> Result<()> {
        for (n, (votes, mine)) in list.iter().enumerate() { self.db.execute("UPDATE answer SET votes = ?, mine = ? WHERE message = ? AND n = ?", params![votes, mine, id, n as i64])?; }
        Ok(())
    }
    /// Somebody's vote, one bit for each answer. A later one replaces it.
    pub fn vote(&self, id: i64, who: &str, options: i64, at: i64) -> Result<bool> {
        let new = self.db.execute("INSERT INTO vote VALUES(?1, ?2, ?3, ?4) ON CONFLICT DO UPDATE SET options = ?3, at = ?4 WHERE at <= ?4", params![id, self.same(who)?, options, at])? > 0;
        self.db.execute("UPDATE answer SET votes = (SELECT count(*) FROM vote v WHERE v.message = answer.message AND v.options >> n & 1),
            mine = EXISTS(SELECT 1 FROM vote v WHERE v.message = answer.message AND v.who = '' AND v.options >> n & 1) WHERE message = ?", [id])?;
        Ok(new)
    }

    // --- files ---

    pub fn file(&self, id: i64, file: File) -> Result<()> { self.db.execute("UPDATE message SET file = ? WHERE id = ?", [file as i64, id]).map(|_| ()) }
    pub fn shape(&self, id: i64, width: i64, height: i64) -> Result<()> { self.db.execute("UPDATE message SET width = ?, height = ? WHERE id = ?", [width, height, id]).map(|_| ()) }
    /// The one look is over.
    pub fn seen_once(&self, id: i64) -> Result<()> { self.db.execute("UPDATE message SET file = 3, source = NULL, preview = NULL, width = 0, height = 0 WHERE id = ?", [id]).map(|_| ()) }
    /// Their files are gone from the phone.
    /// Where a copy of it comes from: a message of the same network as words, or "#" and one of these records.
    pub fn origin(&self, id: i64, origin: &str) -> Result<()> { self.db.execute("UPDATE message SET origin = ?2 WHERE id = ?1", params![id, origin]).map(|_| ()) }
    pub fn copies(&self, id: i64) -> Result<Vec<i64>> { self.ids("SELECT id FROM message WHERE state = 1 AND origin = ?", [format!("#{id}")]) }
    pub fn files_gone(&self) -> Result<()> { self.db.execute("UPDATE message SET file = 0 WHERE file = 2 AND state NOT IN (1, 5)", []).map(|_| ()) }
    pub fn unsent(&self) -> Result<Vec<i64>> { self.ids("SELECT id FROM message WHERE state IN (1, 5) AND file = 2", []) }
    /// Newest first, so that the pictures in front come before old ones.
    pub fn missing(&self, chat: i64, count: i64) -> Result<Vec<i64>> {
        self.ids("SELECT id FROM (SELECT id, kind, file FROM message WHERE chat = ? ORDER BY rank DESC, id DESC LIMIT ?) WHERE file = 0 AND kind IN (1, 3, 4, 10)", [chat, count])
    }

    // --- what the networks haven't been told yet ---

    pub fn todo(&self, net: Net, words: &str) -> Result<()> { self.db.execute("INSERT INTO todo(net, words) VALUES(?, ?)", params![net as i64, words]).map(|_| ()) }
    pub fn next_todo(&self, net: Net) -> Result<Option<(i64, String, i64)>> {
        self.db.prepare_cached("SELECT id, words, tries FROM todo WHERE net = ? ORDER BY id LIMIT 1")?.query_row([net as i64], |r| Ok((r.get(0)?, r.get(1)?, r.get(2)?))).optional()
    }
    pub fn tried(&self, id: i64) -> Result<()> { self.db.execute("UPDATE todo SET tries = tries + 1 WHERE id = ?", [id]).map(|_| ()) }
    pub fn done(&self, id: i64) -> Result<()> { self.db.execute("DELETE FROM todo WHERE id = ?", [id]).map(|_| ()) }

    pub fn choice(&self, n: i64) -> Result<Option<i64>> { self.db.query_row("SELECT value FROM choice WHERE name = ?", [n], |r| r.get(0)).optional() }
    pub fn choose(&self, n: i64, value: i64) -> Result<()> { self.db.execute("INSERT OR REPLACE INTO choice VALUES(?, ?)", [n, value]).map(|_| ()) }
}

#[derive(Clone, Copy)]
pub enum Field { Archived, Pinned, Muted, Unread, Vanish, Blocked }
impl Field {
    fn name(self) -> &'static str {
        match self { Field::Archived => "archived", Field::Pinned => "pinned", Field::Muted => "muted", Field::Unread => "unread", Field::Vanish => "vanish", Field::Blocked => "blocked" }
    }
}
impl From<Mark> for Field { fn from(m: Mark) -> Field { match m { Mark::Archive => Field::Archived, Mark::Pin => Field::Pinned, Mark::Mute => Field::Muted, Mark::Unread => Field::Unread, Mark::Block => Field::Blocked } } }

#[cfg(test)]
mod tests {
    use super::*;
    const ALEX: &str = "s:alex";
    const ALEX_PNI: &str = "s:PNI:alex";
    const RILEY: &str = "s:riley";

    fn store() -> Store { Store::open(Path::new(":memory:")).unwrap() }
    fn said(id: &str, from: &str, at: i64) -> New {
        New { wid: id.into(), sender: from.into(), at, order: at, text: id.into(), counts: !from.is_empty(), state: if from.is_empty() { State::Sending } else { State::Received }, ..New::default() }
    }
    fn count(s: &Store, table: &str) -> i64 { s.db.query_row(&format!("SELECT count(*) FROM {table}"), [], |r| r.get(0)).unwrap() }

    #[test]
    fn a_message_comes_once() {
        let s = store();
        let chat = s.chat(ALEX, false).unwrap();
        s.person(ALEX, "", "+447700900142").unwrap();
        assert!(s.add(chat, &said("A", ALEX, 10)).unwrap().is_some());
        assert!(s.add(chat, &said("A", ALEX, 10)).unwrap().is_none());
        let c = s.about(chat).unwrap().unwrap();
        assert_eq!((c.unread, c.title.as_str()), (1, "+447700900142"));
        s.person(ALEX, "Alex Morgan", "").unwrap();
        assert_eq!(s.about(chat).unwrap().unwrap().title, "Alex Morgan");
        assert_eq!(s.read(chat).unwrap(), vec![(ALEX.to_string(), "A".to_string())]);
        assert!(s.read(chat).unwrap().is_empty());
    }

    #[test]
    fn two_addresses_are_one_person() {
        let s = store();
        let hidden = s.chat(ALEX_PNI, false).unwrap();
        s.add(hidden, &said("A", ALEX_PNI, 10)).unwrap();
        s.person(ALEX_PNI, "", "+447700900142").unwrap();
        s.learn(ALEX_PNI, ALEX).unwrap();
        assert_eq!(s.find(ALEX_PNI).unwrap(), Some(hidden));
        let c = s.about(hidden).unwrap().unwrap();
        assert_eq!((c.key.as_str(), c.title.as_str()), (ALEX, "+447700900142"));
        let s = store();
        let (a, b) = (s.chat(ALEX_PNI, false).unwrap(), s.chat(ALEX, false).unwrap());
        s.add(a, &said("A", ALEX_PNI, 10)).unwrap();
        s.add(b, &said("A", ALEX, 10)).unwrap();
        s.add(a, &said("B", ALEX_PNI, 20)).unwrap();
        s.learn(ALEX_PNI, ALEX).unwrap();
        assert_eq!((s.find(ALEX_PNI).unwrap(), s.about(a).unwrap().is_none()), (Some(b), true));
        assert!(s.by_wid(b, "B", Some(ALEX_PNI)).unwrap().is_some());
        assert_eq!(count(&s, "message"), 2);
    }

    #[test]
    fn a_group_has_read_it_when_all_have() {
        let s = store();
        let chat = s.facts(&Facts { key: "g:1".into(), group: true, members: Some(vec![(ALEX.into(), true), (RILEY.into(), false), (String::new(), false)]), ..Facts::default() }).unwrap();
        assert!(s.is_admin(chat, ALEX).unwrap() && !s.is_admin(chat, "").unwrap());
        let id = s.add(chat, &said("M", "", 10)).unwrap().unwrap();
        let state = || s.message(id).unwrap().unwrap().state;
        assert!(s.state(id, State::Sent).unwrap());
        s.receipt(chat, "M", ALEX, State::Read).unwrap();
        assert_eq!(state(), State::Sent);
        s.receipt(chat, "M", RILEY, State::Delivered).unwrap();
        assert_eq!(state(), State::Delivered);
        s.receipt(chat, "M", RILEY, State::Read).unwrap();
        assert_eq!(state(), State::Read);
        // A late one of a lower kind changes nothing.
        assert!(!s.state(id, State::Delivered).unwrap());
    }

    #[test]
    fn what_waits_can_fail_and_wait_again() {
        let s = store();
        let chat = s.chat(ALEX, false).unwrap();
        let id = s.add(chat, &said("M", "", 10)).unwrap().unwrap();
        assert_eq!(s.waiting().unwrap().len(), 1);
        assert!(s.state(id, State::Failed).unwrap() && s.waiting().unwrap().is_empty());
        assert!(s.state(id, State::Sending).unwrap() && s.sent(id, "N", 12, 12, b"").unwrap() && !s.state(id, State::Failed).unwrap());
        assert_eq!(s.by_wid(chat, "N", Some("")).unwrap(), Some(id));
    }

    #[test]
    fn deleting_leaves_nothing_behind() {
        let s = store();
        let chat = s.chat(ALEX, false).unwrap();
        let mut poll = said("P", ALEX, 10);
        poll.kind = Kind::Poll;
        poll.options = vec![("Curry".into(), 0, false), ("Pizza".into(), 0, false)];
        let id = s.add(chat, &poll).unwrap().unwrap();
        s.vote(id, RILEY, 2, 5).unwrap();
        assert!(!s.vote(id, RILEY, 1, 4).unwrap()); // An older one that came late
        s.vote(id, "", 3, 6).unwrap();
        let votes: Vec<(i64, bool)> = s.db.prepare("SELECT votes, mine FROM answer ORDER BY n").unwrap().query_map([], |r| Ok((r.get(0)?, r.get(1)?))).unwrap().map(|r| r.unwrap()).collect();
        assert_eq!(votes, [(1, true), (2, true)]);
        assert_eq!(s.react(id, ALEX, "👍", 1).unwrap(), "");
        assert_eq!(s.react(id, ALEX, "❤️", 2).unwrap(), "👍");
        s.reactions(id, &[("👍".into(), 3, true), ("🎉".into(), 1, false)]).unwrap();
        assert_eq!(s.db.query_row("SELECT sum(count), count(*) FROM reaction", [], |r| Ok((r.get::<_, i64>(0)?, r.get::<_, i64>(1)?))).unwrap(), (4, 3));
        s.delete(id).unwrap();
        for table in ["message", "reaction", "answer", "vote"] { assert_eq!(count(&s, table), 0, "{table}"); }
    }

    #[test]
    fn a_page_replaces_what_it_covers() {
        let s = store();
        let chat = s.chat("t:5", false).unwrap();
        for (id, at) in [("1", 10), ("2", 20), ("3", 30), ("9", 90)] { s.add(chat, &said(id, "t:5", at)).unwrap(); }
        let page: Vec<New> = [("3", 30), ("8", 80), ("10", 100)].iter().map(|(id, at)| New { text: "new".into(), ..said(id, "t:5", *at) }).collect();
        assert_eq!(s.page(chat, &page, true, 0, false).unwrap().len(), 1); // 9 was deleted meanwhile
        let c = s.about(chat).unwrap().unwrap();
        assert_eq!((c.window, c.unread), (30, 4));
        assert_eq!(s.lowest(chat).unwrap().unwrap().text, "new");
        s.page(chat, &[said("2", "t:5", 20)], false, 30, false).unwrap();
        assert_eq!(s.about(chat).unwrap().unwrap().window, 20);
        assert_eq!(count(&s, "message"), 5);
        // Nothing comes before it, so what was there is gone.
        assert_eq!(s.page(chat, &[], false, 20, true).unwrap().len(), 1);
        // The newest one alone, as the list of chats has it: known, or after a gap
        s.page(chat, &[said("10", "t:5", 100)], true, 0, false).unwrap();
        assert_eq!(s.about(chat).unwrap().unwrap().window, 20);
        s.page(chat, &[said("50", "t:5", 500)], true, 0, false).unwrap();
        assert_eq!(s.about(chat).unwrap().unwrap().window, 500);
    }

    #[test]
    fn disappearing_begins_with_reading() {
        let s = store();
        let chat = s.chat(ALEX, false).unwrap();
        s.add(chat, &New { vanish: 60, ..said("A", ALEX, 10) }).unwrap();
        let mine = s.add(chat, &New { vanish: 60, ..said("B", "", 11) }).unwrap().unwrap();
        assert_eq!(s.next_end().unwrap(), None);
        s.read(chat).unwrap();
        assert!(s.over(now() + 30).unwrap().is_empty() && s.over(now() + 61).unwrap().len() == 1);
        s.state(mine, State::Sent).unwrap();
        assert_eq!(s.over(now() + 61).unwrap().len(), 2);
    }

    #[test]
    fn one_network_goes_and_the_other_stays() {
        let s = store();
        for key in [ALEX, "t:5", "g:1"] { let c = s.chat(key, key == "g:1").unwrap(); s.add(c, &said("A", if key == "g:1" { RILEY } else { key }, 10)).unwrap(); }
        s.todo(Net::Signal, "x").unwrap();
        assert_eq!(s.wipe(Net::Signal).unwrap().len(), 2);
        assert_eq!((count(&s, "chat"), count(&s, "message"), count(&s, "person"), count(&s, "todo")), (1, 1, 1, 0));
    }
}
