// The chats, as the screens read them. Only this service writes. The library
// keeps its keys in a file of its own, which the screens can't read.
use rusqlite::{Connection, OptionalExtension, Result, Row, params};
use std::path::Path;

/// As in whatsapp.h
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default)]
#[repr(i64)]
pub enum Kind { #[default] Words, Photo, Video, Sticker, Voice, Sound, File, Place, Person, Poll, Call, News, Deleted, Once, Unknown }
#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Debug, Default)]
#[repr(i64)]
pub enum State { #[default] Received, Sending, Sent, Delivered, Read, Failed }
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
#[repr(i64)]
pub enum File { NotHere, Coming, Here, Lost }

impl Kind {
    pub fn of(n: i64) -> Kind {
        use Kind::*;
        [Words, Photo, Video, Sticker, Voice, Sound, File, Place, Person, Poll, Call, News, Deleted, Once, Unknown]
            .get(n as usize).copied().unwrap_or(Unknown)
    }
    /// Has a file that can be loaded.
    pub fn has_file(self) -> bool {
        matches!(self, Kind::Photo | Kind::Video | Kind::Sticker | Kind::Voice | Kind::Sound | Kind::File)
    }
}

#[derive(Clone, Default, Debug)]
pub struct Quote { pub id: String, pub sender: String, pub kind: Kind, pub text: String }

/// A message on its way into the records. Sender is empty for the owner's own.
#[derive(Clone, Default, Debug)]
pub struct New {
    pub id: String,
    pub sender: String,
    pub address: String,           // the sender as WhatsApp wrote it, for receipts and answers
    pub at: i64,
    pub kind: Kind,
    pub state: State,
    pub text: String,
    pub forwarded: bool,
    pub starred: bool,
    pub quote: Option<Quote>,
    pub seconds: i64,
    pub bytes: i64,
    pub size: (i64, i64),          // of its small picture
    pub name: String,              // of a file
    pub place: (f64, f64),
    pub proto: Vec<u8>,            // as it came, if there is more to it than words
    pub options: Vec<(String, Vec<u8>)>, // of a poll, with their hashes
    pub many: bool,
    pub counts: bool,              // makes the chat unread
    pub mentions: bool,            // the owner
}

pub struct Message {
    pub id: i64, pub chat: i64, pub jid: String, pub wid: String, pub sender: String, pub at: i64,
    pub kind: Kind, pub state: State, pub text: String, pub file: i64, pub proto: Vec<u8>, pub starred: bool,
    pub address: String, pub quote: Option<String>, pub name: String, pub seconds: i64,
    pub width: i64, pub height: i64,
}

#[derive(Default, Clone, Debug)]
pub struct Chat {
    pub id: i64, pub jid: String, pub group: bool, pub archived: bool, pub pinned: bool, pub muted: i64,
    pub unread: i64, pub vanish: i64, pub number: String, pub title: String, pub blocked: bool, pub address: String,
}

pub struct Store { db: Connection }

const VERSION: i64 = 1;
const TABLES: &str = "
CREATE TABLE chat(
  id INTEGER PRIMARY KEY, jid TEXT NOT NULL UNIQUE, address TEXT NOT NULL DEFAULT '', grp INTEGER NOT NULL DEFAULT 0, name TEXT NOT NULL DEFAULT '',
  at INTEGER NOT NULL DEFAULT 0, archived INTEGER NOT NULL DEFAULT 0, pinned INTEGER NOT NULL DEFAULT 0,
  muted INTEGER NOT NULL DEFAULT 0, unread INTEGER NOT NULL DEFAULT 0, mentioned INTEGER NOT NULL DEFAULT 0,
  closed INTEGER NOT NULL DEFAULT 0, admin INTEGER NOT NULL DEFAULT 0, vanish INTEGER NOT NULL DEFAULT 0,
  blocked INTEGER NOT NULL DEFAULT 0, draft TEXT NOT NULL DEFAULT '', about TEXT NOT NULL DEFAULT '');
CREATE TABLE person(jid TEXT PRIMARY KEY, number TEXT NOT NULL DEFAULT '', name TEXT NOT NULL DEFAULT '', push TEXT NOT NULL DEFAULT '');
CREATE TABLE alias(lid TEXT PRIMARY KEY, jid TEXT NOT NULL);
CREATE TABLE member(chat INTEGER NOT NULL, jid TEXT NOT NULL, admin INTEGER NOT NULL DEFAULT 0, PRIMARY KEY(chat, jid));
CREATE TABLE message(
  id INTEGER PRIMARY KEY AUTOINCREMENT, chat INTEGER NOT NULL, wid TEXT NOT NULL, sender TEXT NOT NULL, address TEXT NOT NULL, at INTEGER NOT NULL,
  kind INTEGER NOT NULL, state INTEGER NOT NULL, text TEXT NOT NULL DEFAULT '', starred INTEGER NOT NULL DEFAULT 0,
  edited INTEGER NOT NULL DEFAULT 0, forwarded INTEGER NOT NULL DEFAULT 0, heard INTEGER NOT NULL DEFAULT 0,
  quote TEXT, quote_sender TEXT, quote_kind INTEGER, quote_text TEXT, seconds INTEGER NOT NULL DEFAULT 0,
  bytes INTEGER NOT NULL DEFAULT 0, width INTEGER NOT NULL DEFAULT 0, height INTEGER NOT NULL DEFAULT 0,
  file INTEGER NOT NULL DEFAULT 0, name TEXT NOT NULL DEFAULT '', latitude REAL, longitude REAL,
  many INTEGER NOT NULL DEFAULT 0, proto BLOB, UNIQUE(chat, wid, sender));
CREATE INDEX message_order ON message(chat, at, id);
CREATE INDEX message_wid ON message(wid);
CREATE INDEX message_waiting ON message(id) WHERE state = 1;
CREATE INDEX message_starred ON message(at) WHERE starred;
CREATE TABLE reaction(message INTEGER NOT NULL, who TEXT NOT NULL, emoji TEXT NOT NULL, at INTEGER NOT NULL, PRIMARY KEY(message, who));
CREATE TABLE receipt(message INTEGER NOT NULL, who TEXT NOT NULL, state INTEGER NOT NULL, PRIMARY KEY(message, who));
CREATE TABLE answer(message INTEGER NOT NULL, n INTEGER NOT NULL, text TEXT NOT NULL, hash BLOB NOT NULL, PRIMARY KEY(message, n));
CREATE TABLE vote(message INTEGER NOT NULL, who TEXT NOT NULL, options INTEGER NOT NULL, at INTEGER NOT NULL, PRIMARY KEY(message, who));
CREATE TABLE todo(id INTEGER PRIMARY KEY AUTOINCREMENT, words TEXT NOT NULL, tries INTEGER NOT NULL DEFAULT 0);
CREATE TABLE choice(name INTEGER PRIMARY KEY, value INTEGER NOT NULL);
CREATE TRIGGER message_gone AFTER DELETE ON message BEGIN
  DELETE FROM reaction WHERE message = old.id; DELETE FROM receipt WHERE message = old.id;
  DELETE FROM answer WHERE message = old.id; DELETE FROM vote WHERE message = old.id;
END;
";

const CHAT: &str = "SELECT c.id, c.jid, c.grp, c.archived, c.pinned, c.muted, c.unread, c.vanish, coalesce(p.number, ''), c.blocked,
  CASE WHEN c.grp THEN c.name WHEN p.name <> '' THEN p.name WHEN p.push <> '' THEN p.push ELSE coalesce(p.number, c.name) END,
  CASE WHEN c.address <> '' THEN c.address ELSE c.jid END
  FROM chat c LEFT JOIN person p ON p.jid = c.jid ";

fn chat_of(r: &Row) -> Result<Chat> {
    Ok(Chat { id: r.get(0)?, jid: r.get(1)?, group: r.get(2)?, archived: r.get(3)?, pinned: r.get::<_, i64>(4)? != 0, muted: r.get(5)?,
              unread: r.get(6)?, vanish: r.get(7)?, number: r.get(8)?, blocked: r.get(9)?, title: r.get(10)?, address: r.get(11)? })
}

const MESSAGE: &str = "SELECT m.id, m.chat, c.jid, m.wid, m.sender, m.at, m.kind, m.state, m.text, m.file, m.proto, m.starred,
  m.address, m.quote, m.name, m.seconds, m.width, m.height
  FROM message m JOIN chat c ON c.id = m.chat ";

fn message_of(r: &Row) -> Result<Message> {
    let state = [State::Received, State::Sending, State::Sent, State::Delivered, State::Read, State::Failed];
    Ok(Message { id: r.get(0)?, chat: r.get(1)?, jid: r.get(2)?, wid: r.get(3)?, sender: r.get(4)?, at: r.get(5)?,
                 kind: Kind::of(r.get(6)?), state: state.get(r.get::<_, i64>(7)? as usize).copied().unwrap_or_default(),
                 text: r.get(8)?, file: r.get(9)?, proto: r.get::<_, Option<Vec<u8>>>(10)?.unwrap_or_default(), starred: r.get(11)?,
                 address: r.get(12)?, quote: r.get(13)?, name: r.get(14)?, seconds: r.get(15)?, width: r.get(16)?, height: r.get(17)? })
}

pub fn is_group(jid: &str) -> bool { jid.ends_with("@g.us") }
pub fn is_lid(jid: &str) -> bool { jid.ends_with("@lid") }
/// The digits of a phone's address, with the plus that people write.
pub fn number_of(jid: &str) -> String {
    match jid.split_once('@') {
        Some((user, "s.whatsapp.net")) => format!("+{user}"),
        _ => String::new(),
    }
}

impl Store {
    pub fn open(path: &Path) -> Result<Store> {
        let db = Connection::open(path)?;
        // The screens only read, so the journal has to be gone after each change.
        db.execute_batch("PRAGMA journal_mode = TRUNCATE; PRAGMA synchronous = NORMAL; PRAGMA busy_timeout = 2000; PRAGMA cache_size = -512;")?;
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

    /// As if this phone had never been linked. Only the owner's choices stay.
    pub fn wipe(&self) -> Result<()> {
        self.db.execute_batch("DELETE FROM message; DELETE FROM chat; DELETE FROM person; DELETE FROM alias; DELETE FROM member; DELETE FROM reaction; DELETE FROM receipt;
            DELETE FROM answer; DELETE FROM vote; DELETE FROM todo; DELETE FROM choice WHERE name >= 100;")
    }
    /// What was deleted stays in the file until then. It can't be done among other changes.
    pub fn vacuum(&self) -> Result<()> { self.db.execute_batch("VACUUM") }

    // --- who is who ---

    /// The hidden address of a number
    pub fn hidden(&self, jid: &str) -> Option<String> { self.db.query_row("SELECT lid FROM alias WHERE jid = ?", [jid], |r| r.get(0)).ok() }

    /// WhatsApp knows each person by a number and by an address that hides it.
    /// The records use the number as soon as it's known.
    pub fn same(&self, jid: &str) -> Result<String> {
        if !is_lid(jid) { return Ok(jid.into()); }
        Ok(self.db.prepare_cached("SELECT jid FROM alias WHERE lid = ?")?.query_row([jid], |r| r.get(0)).optional()?.unwrap_or_else(|| jid.into()))
    }

    pub fn learn(&self, lid: &str, jid: &str) -> Result<()> {
        if !is_lid(lid) || is_lid(jid) || is_group(jid) || self.same(lid)? == jid { return Ok(()); }
        self.all(|s| {
            let (from, to) = (s.find(lid)?, s.find(jid)?);
            s.db.execute("INSERT OR REPLACE INTO alias VALUES(?, ?)", [lid, jid])?;
            s.person(jid)?;
            let old: Option<(String, String)> = s.db.query_row("SELECT name, push FROM person WHERE jid = ?", [lid], |r| Ok((r.get(0)?, r.get(1)?))).optional()?;
            if let Some((name, push)) = old { s.named(jid, &name, &push)?; }
            s.db.execute("DELETE FROM person WHERE jid = ?", [lid])?;
            for (table, field) in [("message", "sender"), ("message", "quote_sender"), ("member", "jid"), ("reaction", "who"), ("receipt", "who"), ("vote", "who")] {
                s.db.execute(&format!("UPDATE OR REPLACE {table} SET {field} = ?2 WHERE {field} = ?1"), [lid, jid])?;
            }
            match (from, to) {
                (Some(from), None) => { s.db.execute("UPDATE chat SET jid = ? WHERE id = ?", params![jid, from])?; }
                (Some(from), Some(to)) => {
                    s.db.execute("UPDATE OR IGNORE message SET chat = ? WHERE chat = ?", [to, from])?;
                    s.db.execute("DELETE FROM message WHERE chat = ?", [from])?;
                    s.db.execute("UPDATE chat SET unread = unread + (SELECT unread FROM chat WHERE id = ?1),
                                  at = max(at, (SELECT at FROM chat WHERE id = ?1)) WHERE id = ?2", [from, to])?;
                    s.db.execute("DELETE FROM chat WHERE id = ?", [from])?;
                }
                _ => {}
            }
            Ok(())
        })
    }

    fn person(&self, jid: &str) -> Result<()> {
        self.db.prepare_cached("INSERT OR IGNORE INTO person(jid, number) VALUES(?, ?)")?.execute([jid, &number_of(jid)])?;
        Ok(())
    }

    /// Name is from the address book of the other phone, and push what people call themselves.
    pub fn named(&self, jid: &str, name: &str, push: &str) -> Result<bool> {
        let jid = self.same(jid)?;
        self.person(&jid)?;
        Ok(self.db.prepare_cached("UPDATE person SET name = CASE WHEN ?2 <> '' THEN ?2 ELSE name END, push = CASE WHEN ?3 <> '' THEN ?3 ELSE push END
            WHERE jid = ?1 AND ((?2 <> '' AND name <> ?2) OR (?3 <> '' AND push <> ?3))")?.execute([&jid, name, push])? > 0)
    }

    pub fn unname(&self, jid: &str) -> Result<()> {
        self.db.execute("UPDATE person SET name = '' WHERE jid = ?", [self.same(jid)?])?;
        Ok(())
    }

    pub fn name(&self, jid: &str) -> Result<String> {
        let jid = self.same(jid)?;
        let found: Option<(String, String, String)> = self.db.prepare_cached("SELECT name, push, number FROM person WHERE jid = ?")?
            .query_row([&jid], |r| Ok((r.get(0)?, r.get(1)?, r.get(2)?))).optional()?;
        let (name, push, number) = found.unwrap_or_default();
        Ok([name, push, number, number_of(&jid)].into_iter().find(|s| !s.is_empty()).unwrap_or_default())
    }

    // --- chats ---

    pub fn find(&self, jid: &str) -> Result<Option<i64>> {
        self.db.prepare_cached("SELECT id FROM chat WHERE jid = ?")?.query_row([self.same(jid)?], |r| r.get(0)).optional()
    }

    pub fn chat(&self, jid: &str) -> Result<i64> {
        if let Some(id) = self.find(jid)? { return Ok(id); }
        let jid = self.same(jid)?;
        if !is_group(&jid) { self.person(&jid)?; }
        self.db.execute("INSERT INTO chat(jid, grp) VALUES(?, ?)", params![jid, is_group(&jid)])?;
        Ok(self.db.last_insert_rowid())
    }

    pub fn about(&self, id: i64) -> Result<Option<Chat>> {
        self.db.prepare_cached(&format!("{CHAT} WHERE c.id = ?"))?.query_row([id], chat_of).optional()
    }

    /// What WhatsApp itself calls this chat, which can hide the number.
    pub fn addressed(&self, id: i64, jid: &str) -> Result<()> {
        self.db.prepare_cached("UPDATE chat SET address = ?2 WHERE id = ?1 AND address <> ?2")?.execute(params![id, jid])?;
        Ok(())
    }

    /// One field of a chat, or nothing if it was like that.
    pub fn set(&self, id: i64, field: Field, value: i64) -> Result<bool> {
        let name = field.name();
        Ok(self.db.execute(&format!("UPDATE chat SET {name} = ?2 WHERE id = ?1 AND {name} <> ?2"), [id, value])? > 0)
    }
    pub fn set_text(&self, id: i64, field: TextField, value: &str) -> Result<bool> {
        let name = match field { TextField::Name => "name", TextField::Draft => "draft", TextField::About => "about" };
        Ok(self.db.execute(&format!("UPDATE chat SET {name} = ?2 WHERE id = ?1 AND {name} <> ?2"), params![id, value])? > 0)
    }

    pub fn members(&self, chat: i64, people: &[(String, bool)], mine: &[String]) -> Result<()> {
        self.all(|s| {
            s.db.execute("DELETE FROM member WHERE chat = ?", [chat])?;
            for (jid, admin) in people {
                let jid = s.same(jid)?;
                let jid = if mine.contains(&jid) { String::new() } else { s.person(&jid)?; jid };
                s.db.prepare_cached("INSERT OR REPLACE INTO member VALUES(?, ?, ?)")?.execute(params![chat, jid, admin])?;
            }
            Ok(())
        })
    }
    pub fn is_admin(&self, chat: i64, who: &str) -> Result<bool> {
        let who = if who.is_empty() { String::new() } else { self.same(who)? };
        Ok(self.db.query_row("SELECT admin FROM member WHERE chat = ? AND jid = ?", params![chat, who], |r| r.get(0)).optional()?.unwrap_or(false))
    }
    pub fn member_count(&self, chat: i64) -> Result<i64> { self.db.query_row("SELECT count(*) FROM member WHERE chat = ?", [chat], |r| r.get(0)) }

    /// The ones that the owner hasn't seen, as (address, id), and forgets them.
    pub fn read(&self, chat: i64) -> Result<Vec<(String, String)>> {
        let count: i64 = self.db.query_row("SELECT max(unread, 0) FROM chat WHERE id = ?", [chat], |r| r.get(0)).optional()?.unwrap_or(0);
        let mut ask = self.db.prepare_cached("SELECT address, wid FROM message WHERE chat = ? AND state = 0 AND sender <> '' AND kind NOT IN (10, 11)
            ORDER BY at DESC, id DESC LIMIT ?")?;
        let list = ask.query_map([chat, count], |r| Ok((r.get(0)?, r.get(1)?)))?.collect::<Result<Vec<_>>>()?;
        self.db.execute("UPDATE chat SET unread = 0, mentioned = 0 WHERE id = ? AND (unread <> 0 OR mentioned)", [chat])?;
        Ok(list)
    }
    /// The owner read everything up to this message on another device.
    pub fn read_until(&self, chat: i64, wids: &[String]) -> Result<bool> {
        let mut newest = 0;
        for wid in wids {
            newest = newest.max(self.db.prepare_cached("SELECT coalesce(max(at), 0) FROM message WHERE chat = ? AND wid = ?")?.query_row(params![chat, wid], |r| r.get(0))?);
        }
        if newest == 0 { return Ok(false); }
        let left: i64 = self.db.query_row("SELECT count(*) FROM message WHERE chat = ? AND at > ? AND state = 0 AND kind NOT IN (10, 11)", [chat, newest], |r| r.get(0))?;
        Ok(self.db.execute("UPDATE chat SET unread = ?2, mentioned = mentioned AND ?2 WHERE id = ?1 AND unread > ?2", [chat, left])? > 0)
    }

    pub fn clear(&self, chat: i64, keep_starred: bool) -> Result<Vec<i64>> {
        self.all(|s| {
            let which = if keep_starred { "chat = ? AND NOT starred" } else { "chat = ?" };
            let ids = s.db.prepare(&format!("SELECT id FROM message WHERE {which}"))?.query_map([chat], |r| r.get(0))?.collect::<Result<Vec<_>>>()?;
            s.db.execute(&format!("DELETE FROM message WHERE {which}"), [chat])?;
            s.db.execute("UPDATE chat SET unread = 0, mentioned = 0 WHERE id = ?", [chat])?;
            s.settle(chat)?;
            Ok(ids)
        })
    }

    /// A chat without messages isn't listed.
    fn settle(&self, chat: i64) -> Result<()> {
        self.db.execute("UPDATE chat SET at = coalesce((SELECT max(at) FROM message WHERE chat = ?1), 0) WHERE id = ?1", [chat])?;
        Ok(())
    }

    // --- messages ---

    /// None if it was known already. It comes again after a power cut, and with the history.
    pub fn add(&self, chat: i64, m: &New) -> Result<Option<i64>> {
        self.all(|s| {
            let sender = if m.sender.is_empty() { String::new() } else { s.same(&m.sender)? };
            if !sender.is_empty() { s.person(&sender)?; }
            // One that couldn't be read at first and now comes again
            s.db.prepare_cached("DELETE FROM message WHERE chat = ? AND wid = ? AND sender = ? AND kind = 14 AND name = 'later'")?.execute(params![chat, m.id, sender])?;
            let q = m.quote.as_ref();
            let quote_sender = match q { Some(q) if !q.sender.is_empty() => Some(s.same(&q.sender)?), Some(_) => Some(String::new()), None => None };
            let n = s.db.prepare_cached("INSERT OR IGNORE INTO message(chat, wid, sender, address, at, kind, state, text, starred, forwarded, quote, quote_sender,
                quote_kind, quote_text, seconds, bytes, width, height, name, latitude, longitude, many, proto)
                VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14, ?15, ?16, ?17, ?18, ?19, ?20, ?21, ?22, ?23)")?
                .execute(params![chat, m.id, sender, m.address, m.at, m.kind as i64, m.state as i64, m.text, m.starred, m.forwarded, q.map(|q| &q.id), quote_sender,
                    q.map(|q| q.kind as i64), q.map(|q| &q.text), m.seconds, m.bytes, m.size.0, m.size.1, m.name,
                    (m.kind == Kind::Place).then_some(m.place.0), (m.kind == Kind::Place).then_some(m.place.1), m.many,
                    (!m.proto.is_empty()).then_some(&m.proto)])?;
            if n == 0 { return Ok(None); }
            let id = s.db.last_insert_rowid();
            for (n, (text, hash)) in m.options.iter().enumerate() {
                s.db.execute("INSERT INTO answer VALUES(?, ?, ?, ?)", params![id, n as i64, text, hash])?;
            }
            s.db.prepare_cached("UPDATE chat SET at = max(at, ?2), unread = max(unread, 0) + ?3, mentioned = mentioned OR ?4 WHERE id = ?1")?
                .execute(params![chat, m.at, m.counts, m.mentions])?;
            Ok(Some(id))
        })
    }

    pub fn message(&self, id: i64) -> Result<Option<Message>> {
        self.db.prepare_cached(&format!("{MESSAGE} WHERE m.id = ?"))?.query_row([id], message_of).optional()
    }
    /// By WhatsApp's own id, which is only unique for one sender in one chat.
    pub fn by_wid(&self, chat: i64, wid: &str, sender: Option<&str>) -> Result<Option<i64>> {
        let sender = sender.map(|s| self.same(s)).transpose()?;
        self.db.prepare_cached("SELECT id FROM message WHERE chat = ?1 AND wid = ?2 AND (?3 IS NULL OR sender = ?3)")?
            .query_row(params![chat, wid, sender], |r| r.get(0)).optional()
    }
    pub fn last(&self, chat: i64) -> Result<Option<Message>> {
        self.db.prepare(&format!("{MESSAGE} WHERE m.chat = ? AND m.kind NOT IN (10, 11) ORDER BY m.at DESC, m.id DESC LIMIT 1"))?.query_row([chat], message_of).optional()
    }
    pub fn waiting(&self) -> Result<Vec<Message>> {
        self.db.prepare(&format!("{MESSAGE} WHERE m.state = 1 ORDER BY m.id"))?.query_map([], message_of)?.collect()
    }

    pub fn state(&self, id: i64, state: State) -> Result<bool> {
        let was = match self.message(id)? { Some(m) => m.state, None => return Ok(false) };
        // It only gets better, except that one which waited can fail, and a failed one waits again.
        let may = match state { State::Failed => was == State::Sending, State::Sending => was == State::Failed, _ => was != State::Received && (was < state || was == State::Failed) };
        if may { self.db.execute("UPDATE message SET state = ? WHERE id = ?", [state as i64, id])?; }
        Ok(may)
    }

    /// A receipt of one person. In a group it counts once everybody has sent one.
    pub fn receipt(&self, chat: i64, wid: &str, who: &str, state: State) -> Result<bool> {
        let Some(id) = self.by_wid(chat, wid, Some(""))? else { return Ok(false) };
        if !self.about(chat)?.is_some_and(|c| c.group) { return self.state(id, state); }
        self.db.prepare_cached("INSERT INTO receipt VALUES(?1, ?2, ?3) ON CONFLICT DO UPDATE SET state = max(state, ?3)")?.execute(params![id, self.same(who)?, state as i64])?;
        let others = self.db.query_row("SELECT count(*) FROM member WHERE chat = ? AND jid <> ''", [chat], |r| r.get::<_, i64>(0))?.max(1);
        let have: i64 = self.db.query_row("SELECT count(*) FROM receipt WHERE message = ? AND state >= ?", [id, state as i64], |r| r.get(0))?;
        if have >= others { self.state(id, state) } else { Ok(false) }
    }

    pub fn edit(&self, id: i64, text: &str) -> Result<()> {
        self.db.execute("UPDATE message SET text = ?, edited = 1 WHERE id = ?", params![text, id])?;
        Ok(())
    }
    /// Its author took it back. A line stays in its place.
    pub fn take_back(&self, id: i64) -> Result<()> {
        self.all(|s| {
            s.db.execute("UPDATE message SET kind = ?, text = '', name = '', proto = NULL, file = 0, width = 0, height = 0, starred = 0, quote = NULL,
                quote_sender = NULL, quote_text = NULL WHERE id = ?", [Kind::Deleted as i64, id])?;
            s.db.execute("DELETE FROM reaction WHERE message = ?", [id])?;
            Ok(())
        })
    }
    pub fn delete(&self, id: i64) -> Result<()> {
        let Some(m) = self.message(id)? else { return Ok(()) };
        self.all(|s| { s.db.execute("DELETE FROM message WHERE id = ?", [id])?; s.settle(m.chat) })
    }
    pub fn star(&self, id: i64, on: bool) -> Result<bool> { Ok(self.db.execute("UPDATE message SET starred = ?2 WHERE id = ?1 AND starred <> ?2", params![id, on])? > 0) }
    pub fn heard(&self, id: i64) -> Result<bool> { Ok(self.db.execute("UPDATE message SET heard = 1 WHERE id = ? AND NOT heard", [id])? > 0) }

    /// An empty one takes it back.
    pub fn react(&self, id: i64, who: &str, emoji: &str, at: i64) -> Result<()> {
        let who = if who.is_empty() { String::new() } else { self.same(who)? };
        if emoji.is_empty() { self.db.execute("DELETE FROM reaction WHERE message = ? AND who = ?", params![id, who])?; }
        else { self.db.execute("INSERT OR REPLACE INTO reaction VALUES(?, ?, ?, ?)", params![id, who, emoji, at])?; }
        Ok(())
    }

    pub fn answers(&self, id: i64) -> Result<Vec<(String, Vec<u8>)>> {
        self.db.prepare("SELECT text, hash FROM answer WHERE message = ? ORDER BY n")?.query_map([id], |r| Ok((r.get(0)?, r.get(1)?)))?.collect()
    }
    pub fn vote(&self, id: i64, who: &str, options: i64, at: i64) -> Result<bool> {
        let who = if who.is_empty() { String::new() } else { self.same(who)? };
        Ok(self.db.execute("INSERT INTO vote VALUES(?1, ?2, ?3, ?4) ON CONFLICT DO UPDATE SET options = ?3, at = ?4 WHERE at <= ?4", params![id, who, options, at])? > 0)
    }

    // --- files ---

    pub fn file(&self, id: i64, file: File) -> Result<()> {
        self.db.execute("UPDATE message SET file = ? WHERE id = ?", [file as i64, id])?;
        Ok(())
    }
    pub fn shape(&self, id: i64, width: i64, height: i64) -> Result<()> {
        self.db.execute("UPDATE message SET width = ?, height = ? WHERE id = ?", [width, height, id])?;
        Ok(())
    }
    pub fn proto(&self, id: i64, proto: &[u8]) -> Result<()> {
        self.db.execute("UPDATE message SET proto = ? WHERE id = ?", params![proto, id])?;
        Ok(())
    }
    /// Their files are gone from the phone.
    pub fn files_gone(&self) -> Result<()> { self.db.execute("UPDATE message SET file = 0 WHERE file = 2 AND state NOT IN (1, 5)", []).map(|_| ()) }
    pub fn unsent(&self) -> Result<Vec<i64>> { self.db.prepare("SELECT id FROM message WHERE state IN (1, 5) AND file = 2")?.query_map([], |r| r.get(0))?.collect() }
    /// Newest first, so that the pictures in front come before old ones.
    pub fn missing(&self, chat: i64, count: i64) -> Result<Vec<i64>> {
        self.db.prepare("SELECT id FROM (SELECT id, kind, file FROM message WHERE chat = ? ORDER BY at DESC, id DESC LIMIT ?) WHERE file = 0 AND kind IN (1, 3, 4)")?
            .query_map([chat, count], |r| r.get(0))?.collect()
    }

    // --- what WhatsApp hasn't been told yet ---

    pub fn todo(&self, words: &str) -> Result<()> { self.db.execute("INSERT INTO todo(words) VALUES(?)", [words]).map(|_| ()) }
    pub fn next_todo(&self) -> Result<Option<(i64, String, i64)>> {
        self.db.query_row("SELECT id, words, tries FROM todo ORDER BY id LIMIT 1", [], |r| Ok((r.get(0)?, r.get(1)?, r.get(2)?))).optional()
    }
    pub fn tried(&self, id: i64) -> Result<()> { self.db.execute("UPDATE todo SET tries = tries + 1 WHERE id = ?", [id]).map(|_| ()) }
    pub fn done(&self, id: i64) -> Result<()> { self.db.execute("DELETE FROM todo WHERE id = ?", [id]).map(|_| ()) }

    pub fn choice(&self, n: i64) -> Result<Option<i64>> { self.db.query_row("SELECT value FROM choice WHERE name = ?", [n], |r| r.get(0)).optional() }
    pub fn choose(&self, n: i64, value: i64) -> Result<()> { self.db.execute("INSERT OR REPLACE INTO choice VALUES(?, ?)", [n, value]).map(|_| ()) }
}

#[derive(Clone, Copy)]
pub enum Field { Archived, Pinned, Muted, Unread, Closed, Admin, Vanish, Blocked }
impl Field {
    fn name(self) -> &'static str {
        match self {
            Field::Archived => "archived", Field::Pinned => "pinned", Field::Muted => "muted", Field::Unread => "unread", Field::Closed => "closed",
            Field::Admin => "admin", Field::Vanish => "vanish", Field::Blocked => "blocked",
        }
    }
}
#[derive(Clone, Copy)]
pub enum TextField { Name, Draft, About }

#[cfg(test)]
mod tests {
    use super::*;
    const ALEX: &str = "447700900142@s.whatsapp.net";
    const ALEX_LID: &str = "1000000142@lid";
    const RILEY: &str = "447700900468@s.whatsapp.net";

    fn store() -> Store { Store::open(Path::new(":memory:")).unwrap() }
    fn said(id: &str, from: &str, at: i64) -> New {
        New { id: id.into(), sender: from.into(), address: from.into(), at, text: id.into(), counts: !from.is_empty(), state: if from.is_empty() { State::Sending } else { State::Received }, ..New::default() }
    }

    #[test]
    fn a_message_comes_once() {
        let s = store();
        let chat = s.chat(ALEX).unwrap();
        assert!(s.add(chat, &said("A", ALEX, 10)).unwrap().is_some());
        assert!(s.add(chat, &said("A", ALEX, 10)).unwrap().is_none());
        let c = s.about(chat).unwrap().unwrap();
        assert_eq!((c.unread, c.title.as_str()), (1, "+447700900142"));
        s.named(ALEX, "", "alex m").unwrap();
        s.named(ALEX, "Alex Morgan", "").unwrap();
        assert_eq!(s.about(chat).unwrap().unwrap().title, "Alex Morgan");
        assert_eq!(s.read(chat).unwrap(), vec![(ALEX.to_string(), "A".to_string())]);
        assert!(s.read(chat).unwrap().is_empty());
    }

    #[test]
    fn two_addresses_are_one_person() {
        let s = store();
        let hidden = s.chat(ALEX_LID).unwrap();
        s.add(hidden, &said("A", ALEX_LID, 10)).unwrap();
        s.named(ALEX_LID, "", "Alex").unwrap();
        // First only the address is known, then a chat with the number exists as well.
        s.learn(ALEX_LID, ALEX).unwrap();
        assert_eq!(s.find(ALEX_LID).unwrap(), Some(hidden));
        assert_eq!(s.about(hidden).unwrap().unwrap().jid, ALEX);
        assert_eq!(s.name(ALEX_LID).unwrap(), "Alex");
        let s = store();
        let (a, b) = (s.chat(ALEX_LID).unwrap(), s.chat(ALEX).unwrap());
        s.add(a, &said("A", ALEX_LID, 10)).unwrap();
        s.add(b, &said("A", ALEX, 10)).unwrap();
        s.add(a, &said("B", ALEX_LID, 20)).unwrap();
        s.learn(ALEX_LID, ALEX).unwrap();
        assert_eq!((s.find(ALEX_LID).unwrap(), s.about(a).unwrap().is_none()), (Some(b), true));
        assert!(s.by_wid(b, "B", Some(ALEX_LID)).unwrap().is_some());
        let n: i64 = s.db.query_row("SELECT count(*) FROM message", [], |r| r.get(0)).unwrap();
        assert_eq!(n, 2);
    }

    #[test]
    fn a_group_has_read_it_when_all_have() {
        let s = store();
        let chat = s.chat("1@g.us").unwrap();
        s.members(chat, &[(ALEX.into(), true), (RILEY.into(), false), ("me@s.whatsapp.net".into(), false)], &["me@s.whatsapp.net".into()]).unwrap();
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
        let chat = s.chat(ALEX).unwrap();
        let id = s.add(chat, &said("M", "", 10)).unwrap().unwrap();
        assert_eq!(s.waiting().unwrap().len(), 1);
        assert!(s.state(id, State::Failed).unwrap() && s.waiting().unwrap().is_empty());
        assert!(s.state(id, State::Sending).unwrap() && s.state(id, State::Read).unwrap() && !s.state(id, State::Failed).unwrap());
    }

    #[test]
    fn deleting_leaves_nothing_behind() {
        let s = store();
        let chat = s.chat(ALEX).unwrap();
        let mut poll = said("P", ALEX, 10);
        poll.kind = Kind::Poll;
        poll.options = vec![("Curry".into(), vec![1]), ("Pizza".into(), vec![2])];
        let id = s.add(chat, &poll).unwrap().unwrap();
        s.vote(id, RILEY, 2, 5).unwrap();
        assert!(!s.vote(id, RILEY, 1, 4).unwrap()); // An older one that came late
        s.react(id, ALEX, "👍", 1).unwrap();
        s.star(id, true).unwrap();
        assert!(s.clear(chat, true).unwrap().is_empty());
        s.delete(id).unwrap();
        for table in ["message", "reaction", "answer", "vote"] {
            assert_eq!(s.db.query_row(&format!("SELECT count(*) FROM {table}"), [], |r| r.get::<_, i64>(0)).unwrap(), 0, "{table}");
        }
        let at: i64 = s.db.query_row("SELECT at FROM chat", [], |r| r.get(0)).unwrap();
        assert_eq!(at, 0);
    }

    #[test]
    fn read_elsewhere() {
        let s = store();
        let chat = s.chat(ALEX).unwrap();
        for (i, id) in ["A", "B", "C"].iter().enumerate() { s.add(chat, &said(id, ALEX, 10 + i as i64)).unwrap(); }
        s.read_until(chat, &["B".into()]).unwrap();
        assert_eq!(s.about(chat).unwrap().unwrap().unread, 1);
        s.read_until(chat, &["unknown".into()]).unwrap();
        s.read_until(chat, &["C".into()]).unwrap();
        assert_eq!(s.about(chat).unwrap().unwrap().unread, 0);
    }
}
