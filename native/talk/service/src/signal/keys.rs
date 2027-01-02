//! Signal's own records: the owner's keys, a session with each phone that they write to,
//! and what is known about people and groups. Whoever has this file can read along and
//! write as the owner, so it stays in a folder that only this service can enter.
//!
//! One step of a session may never be taken back. So each change is on the disk before
//! a message leaves, and an opened one is kept here until the chats have it.
use async_trait::async_trait;
use chrono::{DateTime, Utc};
use libsignal_service::pre_keys::{KyberPreKeyStoreExt, PreKeysStore, SignedPreKeyStoreExt};

use libsignal_service::protocol::{
    CiphertextMessageType, DeviceId, Direction, GenericSignedPreKey, IdentityChange, IdentityKey, IdentityKeyPair, IdentityKeyStore, KyberPreKeyId, KyberPreKeyRecord, KyberPreKeyStore,
    PreKeyId, PreKeyRecord, PreKeyStore, ProtocolAddress, ProtocolStore, PublicKey, SenderKeyRecord, SenderKeyStore, ServiceId, SessionRecord, SessionStore, SignalProtocolError, SignedPreKeyId,
    SignedPreKeyRecord, SignedPreKeyStore,
};
use libsignal_service::session_store::SessionStoreExt;
use rusqlite::{Connection, OptionalExtension, ToSql, params, types::FromSql};
use std::path::Path;
use parking_lot::{ReentrantMutex, ReentrantMutexGuard};
use std::sync::Arc;
use uuid::Uuid;

type Kept<T> = Result<T, SignalProtocolError>;
type Db<T> = rusqlite::Result<T>;

const VERSION: i64 = 1;
// "who" is 0 for the account itself and 1 for the name that its number has (PNI).
const TABLES: &str = "
CREATE TABLE fact(name TEXT PRIMARY KEY, value BLOB NOT NULL) WITHOUT ROWID;
CREATE TABLE session(who INTEGER NOT NULL, address TEXT NOT NULL, device INTEGER NOT NULL, record BLOB NOT NULL, PRIMARY KEY(who, address, device)) WITHOUT ROWID;
CREATE TABLE identity(who INTEGER NOT NULL, address TEXT NOT NULL, key BLOB NOT NULL, PRIMARY KEY(who, address)) WITHOUT ROWID;
CREATE TABLE sender(who INTEGER NOT NULL, address TEXT NOT NULL, device INTEGER NOT NULL, distribution BLOB NOT NULL, record BLOB NOT NULL, PRIMARY KEY(who, address, device, distribution)) WITHOUT ROWID;
-- kind: 0 once, 1 signed, 2 Kyber once, 3 Kyber for when the others are used up. stale: since when newer ones are there
CREATE TABLE prekey(who INTEGER NOT NULL, kind INTEGER NOT NULL, id INTEGER NOT NULL, record BLOB NOT NULL, stale INTEGER, PRIMARY KEY(who, kind, id)) WITHOUT ROWID;
CREATE TABLE used(who INTEGER NOT NULL, kyber INTEGER NOT NULL, signed INTEGER NOT NULL, base BLOB NOT NULL, PRIMARY KEY(who, kyber, signed, base)) WITHOUT ROWID;
-- A person is known by an address (ACI), or only by that of their number (PNI).
-- asked: they wrote to the owner's number, and don't know that the address is the same one.
-- timer and turn: after how many seconds messages disappear, and how often that was changed
CREATE TABLE person(key TEXT PRIMARY KEY, pni TEXT, number TEXT, name TEXT NOT NULL DEFAULT '', about TEXT NOT NULL DEFAULT '', profile BLOB, fetched INTEGER NOT NULL DEFAULT 0, found INTEGER NOT NULL DEFAULT 0,
  asked INTEGER NOT NULL DEFAULT 0, timer INTEGER NOT NULL DEFAULT 0, turn INTEGER NOT NULL DEFAULT 1, blocked INTEGER NOT NULL DEFAULT 0) WITHOUT ROWID;
CREATE INDEX person_pni ON person(pni);
CREATE TABLE grp(key TEXT PRIMARY KEY, id TEXT NOT NULL UNIQUE, revision INTEGER NOT NULL, state TEXT NOT NULL) WITHOUT ROWID;
-- Opened, and not in the chats yet
CREATE TABLE opened(id INTEGER PRIMARY KEY AUTOINCREMENT, head TEXT NOT NULL, body BLOB NOT NULL);
-- What left in the last days, for a phone that couldn't read it
CREATE TABLE sent(at INTEGER NOT NULL, whom TEXT NOT NULL, body BLOB NOT NULL, PRIMARY KEY(at, whom)) WITHOUT ROWID;
-- What this phone couldn't read, and asked for once more
CREATE TABLE missed(who TEXT NOT NULL, at INTEGER NOT NULL, since INTEGER NOT NULL, said INTEGER NOT NULL DEFAULT 0, PRIMARY KEY(who, at)) WITHOUT ROWID;
";
#[derive(Clone, Copy)]
enum Key { Once, Signed, Kyber, Last }

#[derive(Clone)]
pub struct Keys { db: Arc<ReentrantMutex<Connection>>, pni: bool }

fn bad(e: rusqlite::Error) -> SignalProtocolError { log::error!("signal's records: {e}"); SignalProtocolError::InvalidState("records", e.to_string()) }
fn none(what: &'static str) -> SignalProtocolError { SignalProtocolError::InvalidArgument(format!("no {what}")) }

impl Keys {
    pub fn open(path: &Path) -> Db<Keys> {
        let db = Connection::open(path)?;
        db.pragma_update(None, "journal_mode", "WAL")?;
        db.pragma_update(None, "synchronous", "FULL")?;
        db.pragma_update(None, "secure_delete", true)?;
        db.busy_timeout(std::time::Duration::from_secs(5))?;
        if db.pragma_query_value(None, "user_version", |r| r.get::<_, i64>(0))? < VERSION {
            db.execute_batch(&format!("BEGIN; {TABLES} PRAGMA user_version = {VERSION}; COMMIT"))?;
        }
        Ok(Keys { db: Arc::new(ReentrantMutex::new(db)), pni: false })
    }
    /// The same records, for what comes to the owner's number
    pub fn of_number(&self) -> Keys { Keys { db: self.db.clone(), pni: true } }
    /// Only one thread ever asks. The library wants to hear it from a lock.
    pub fn db(&self) -> ReentrantMutexGuard<'_, Connection> { self.db.lock() }
    fn who(&self) -> i64 { self.pni as i64 }

    /// As if nobody had ever joined here
    pub fn forget(&self) -> Db<()> {
        self.db().execute_batch("BEGIN; DELETE FROM fact; DELETE FROM session; DELETE FROM identity; DELETE FROM sender; DELETE FROM prekey; DELETE FROM used; DELETE FROM person;
            DELETE FROM grp; DELETE FROM opened; DELETE FROM sent; DELETE FROM missed; COMMIT; PRAGMA wal_checkpoint(TRUNCATE);")
    }

    pub fn begin(&self) -> Db<()> { self.db().execute_batch("BEGIN IMMEDIATE") }
    pub fn commit(&self) -> Db<()> { self.db().execute_batch("COMMIT") }
    pub fn give_up(&self) { let db = self.db(); if !db.is_autocommit() { let _ = db.execute_batch("ROLLBACK"); } }

    pub fn fact<T: FromSql>(&self, name: &str) -> Db<Option<T>> { self.db().prepare_cached("SELECT value FROM fact WHERE name = ?")?.query_row([name], |r| r.get(0)).optional() }
    pub fn set(&self, name: &str, value: &dyn ToSql) -> Db<()> { self.db().prepare_cached("INSERT INTO fact VALUES(?1, ?2) ON CONFLICT DO UPDATE SET value = ?2")?.execute(params![name, value]).map(|_| ()) }
    fn mine<T: FromSql>(&self, name: &str) -> Kept<Option<T>> { self.fact(&format!("{name}-{}", self.who())).map_err(bad) }
    fn set_mine(&self, name: &str, value: &dyn ToSql) -> Kept<()> { self.set(&format!("{name}-{}", self.who()), value).map_err(bad) }

    pub fn set_identity(&self, pair: &IdentityKeyPair, registration: u32) -> Kept<()> { self.set_mine("identity", &pair.serialize().into_vec())?; self.set_mine("registration", &registration) }

    fn key(&self, kind: Key, id: u32) -> Kept<Option<Vec<u8>>> {
        self.db().prepare_cached("SELECT record FROM prekey WHERE who = ? AND kind = ? AND id = ?").map_err(bad)?
            .query_row(params![self.who(), kind as i64, id], |r| r.get(0)).optional().map_err(bad)
    }
    fn keys(&self, kind: Key) -> Kept<Vec<Vec<u8>>> {
        let db = self.db();
        let mut q = db.prepare_cached("SELECT record FROM prekey WHERE who = ? AND kind = ? ORDER BY id").map_err(bad)?;
        q.query_map(params![self.who(), kind as i64], |r| r.get(0)).and_then(Iterator::collect).map_err(bad)
    }
    fn put(&self, kind: Key, id: u32, record: Vec<u8>) -> Kept<()> {
        self.db().prepare_cached("INSERT OR REPLACE INTO prekey(who, kind, id, record) VALUES(?, ?, ?, ?)").map_err(bad)?.execute(params![self.who(), kind as i64, id, record]).map(|_| ()).map_err(bad)
    }
    fn drop_key(&self, kind: Key, id: u32) -> Kept<()> {
        self.db().prepare_cached("DELETE FROM prekey WHERE who = ? AND kind = ? AND id = ?").map_err(bad)?.execute(params![self.who(), kind as i64, id]).map(|_| ()).map_err(bad)
    }
    fn stale(&self, kind: Key, since: DateTime<Utc>) -> Kept<()> {
        self.db().execute("UPDATE prekey SET stale = ? WHERE who = ? AND kind = ? AND stale IS NULL", params![since.timestamp(), self.who(), kind as i64]).map(|_| ()).map_err(bad)
    }
    /// The oldest go, as long as enough stay. Somebody may still have one of them.
    fn drop_stale(&self, kind: Key, before: DateTime<Utc>, keep: usize) -> Kept<()> {
        self.db().execute("DELETE FROM prekey WHERE who = ?1 AND kind = ?2 AND id IN (SELECT id FROM prekey WHERE who = ?1 AND kind = ?2 AND stale < ?3
            ORDER BY stale, id LIMIT max(0, (SELECT count(*) FROM prekey WHERE who = ?1 AND kind = ?2) - ?4))", params![self.who(), kind as i64, before.timestamp(), keep as i64]).map(|_| ()).map_err(bad)
    }
}

#[async_trait(?Send)]
impl SessionStore for Keys {
    async fn load_session(&self, a: &ProtocolAddress) -> Kept<Option<SessionRecord>> {
        let found: Option<Vec<u8>> = self.db().prepare_cached("SELECT record FROM session WHERE who = ? AND address = ? AND device = ?").map_err(bad)?
            .query_row(params![self.who(), a.name(), u32::from(a.device_id())], |r| r.get(0)).optional().map_err(bad)?;
        found.map(|b| SessionRecord::deserialize(&b)).transpose()
    }
    async fn store_session(&mut self, a: &ProtocolAddress, record: &SessionRecord) -> Kept<()> {
        self.db().prepare_cached("INSERT OR REPLACE INTO session VALUES(?, ?, ?, ?)").map_err(bad)?
            .execute(params![self.who(), a.name(), u32::from(a.device_id()), record.serialize()?]).map(|_| ()).map_err(bad)
    }
}

#[async_trait(?Send)]
impl SessionStoreExt for Keys {
    async fn get_sub_device_sessions(&self, name: &ServiceId) -> Kept<Vec<DeviceId>> {
        let db = self.db();
        let mut q = db.prepare_cached("SELECT device FROM session WHERE who = ? AND address = ? AND device <> 1").map_err(bad)?;
        let all: Vec<u32> = q.query_map(params![self.who(), name.service_id_string()], |r| r.get(0)).and_then(Iterator::collect).map_err(bad)?;
        Ok(all.into_iter().filter_map(|d| DeviceId::try_from(d).ok()).collect())
    }
    async fn delete_session(&self, a: &ProtocolAddress) -> Kept<()> {
        self.db().execute("DELETE FROM session WHERE who = ? AND address = ? AND device = ?", params![self.who(), a.name(), u32::from(a.device_id())]).map(|_| ()).map_err(bad)
    }
    async fn delete_all_sessions(&self, name: &ServiceId) -> Kept<usize> {
        self.db().execute("DELETE FROM session WHERE who = ? AND address = ?", params![self.who(), name.service_id_string()]).map_err(bad)
    }
}

#[async_trait(?Send)]
impl IdentityKeyStore for Keys {
    async fn get_identity_key_pair(&self) -> Kept<IdentityKeyPair> { IdentityKeyPair::try_from(self.mine::<Vec<u8>>("identity")?.ok_or_else(|| none("identity"))?.as_slice()) }
    async fn get_local_registration_id(&self) -> Kept<u32> { self.mine("registration")?.ok_or_else(|| none("registration")) }
    /// A person has one for all devices. A new one is trusted, and the chat says so.
    async fn save_identity(&mut self, a: &ProtocolAddress, key: &IdentityKey) -> Kept<IdentityChange> {
        let was = self.get_identity(a).await?;
        if was.as_ref() != Some(key) {
            self.db().execute("INSERT OR REPLACE INTO identity VALUES(?, ?, ?)", params![self.who(), a.name(), key.serialize().into_vec()]).map_err(bad)?;
            if was.is_some() && !self.pni { self.set("moved", &a.name()).map_err(bad)?; }
        }
        Ok(IdentityChange::from_changed(was.is_some_and(|w| w != *key)))
    }
    async fn is_trusted_identity(&self, _: &ProtocolAddress, _: &IdentityKey, _: Direction) -> Kept<bool> { Ok(true) }
    async fn get_identity(&self, a: &ProtocolAddress) -> Kept<Option<IdentityKey>> {
        let found: Option<Vec<u8>> = self.db().prepare_cached("SELECT key FROM identity WHERE who = ? AND address = ?").map_err(bad)?
            .query_row(params![self.who(), a.name()], |r| r.get(0)).optional().map_err(bad)?;
        found.map(|b| IdentityKey::decode(&b)).transpose()
    }
}

#[async_trait(?Send)]
impl PreKeyStore for Keys {
    async fn get_pre_key(&self, id: PreKeyId) -> Kept<PreKeyRecord> { PreKeyRecord::deserialize(&self.key(Key::Once, id.into())?.ok_or(SignalProtocolError::InvalidPreKeyId)?) }
    async fn save_pre_key(&mut self, id: PreKeyId, record: &PreKeyRecord) -> Kept<()> { self.put(Key::Once, id.into(), record.serialize()?) }
    async fn remove_pre_key(&mut self, id: PreKeyId) -> Kept<()> { self.drop_key(Key::Once, id.into()) }
}

#[async_trait(?Send)]
impl SignedPreKeyStore for Keys {
    async fn get_signed_pre_key(&self, id: SignedPreKeyId) -> Kept<SignedPreKeyRecord> { SignedPreKeyRecord::deserialize(&self.key(Key::Signed, id.into())?.ok_or(SignalProtocolError::InvalidSignedPreKeyId)?) }
    async fn save_signed_pre_key(&mut self, id: SignedPreKeyId, record: &SignedPreKeyRecord) -> Kept<()> { self.put(Key::Signed, id.into(), record.serialize()?) }
}
#[async_trait(?Send)]
impl SignedPreKeyStoreExt for Keys {
    async fn load_signed_pre_keys(&self) -> Kept<Vec<SignedPreKeyRecord>> { self.keys(Key::Signed)?.iter().map(|b| SignedPreKeyRecord::deserialize(b)).collect() }
    async fn remove_signed_pre_key(&mut self, id: SignedPreKeyId) -> Kept<()> { self.drop_key(Key::Signed, id.into()) }
}

#[async_trait(?Send)]
impl KyberPreKeyStore for Keys {
    async fn get_kyber_pre_key(&self, id: KyberPreKeyId) -> Kept<KyberPreKeyRecord> {
        let found = match self.key(Key::Kyber, id.into())? { None => self.key(Key::Last, id.into())?, found => found };
        KyberPreKeyRecord::deserialize(&found.ok_or(SignalProtocolError::InvalidKyberPreKeyId)?)
    }
    async fn save_kyber_pre_key(&mut self, id: KyberPreKeyId, record: &KyberPreKeyRecord) -> Kept<()> { self.put(Key::Kyber, id.into(), record.serialize()?) }
    /// The one for when all others are used up works again and again, but never twice with the same key.
    async fn mark_kyber_pre_key_used(&mut self, id: KyberPreKeyId, signed: SignedPreKeyId, base: &PublicKey) -> Kept<()> {
        if self.key(Key::Last, id.into())?.is_none() { return self.drop_key(Key::Kyber, id.into()); }
        let new = self.db().execute("INSERT OR IGNORE INTO used VALUES(?, ?, ?, ?)", params![self.who(), u32::from(id), u32::from(signed), base.serialize().into_vec()]).map_err(bad)?;
        if new == 0 { return Err(SignalProtocolError::InvalidMessage(CiphertextMessageType::PreKey, "reused base key".into())); }
        Ok(())
    }
}
#[async_trait(?Send)]
impl KyberPreKeyStoreExt for Keys {
    async fn store_last_resort_kyber_pre_key(&mut self, id: KyberPreKeyId, record: &KyberPreKeyRecord) -> Kept<()> { self.put(Key::Last, id.into(), record.serialize()?) }
    async fn load_last_resort_kyber_pre_keys(&self) -> Kept<Vec<KyberPreKeyRecord>> { self.keys(Key::Last)?.iter().map(|b| KyberPreKeyRecord::deserialize(b)).collect() }
    async fn remove_kyber_pre_key(&mut self, id: KyberPreKeyId) -> Kept<()> {
        self.db().execute("DELETE FROM used WHERE who = ? AND kyber = ?", params![self.who(), u32::from(id)]).map_err(bad)?;
        self.drop_key(Key::Kyber, id.into())?;
        self.drop_key(Key::Last, id.into())
    }
    async fn mark_stale_one_time_kyber_pre_keys(&mut self, since: DateTime<Utc>) -> Kept<()> { self.stale(Key::Kyber, since) }
    async fn delete_all_stale_one_time_kyber_pre_keys(&mut self, before: DateTime<Utc>, keep: usize) -> Kept<()> { self.drop_stale(Key::Kyber, before, keep) }
}

#[async_trait(?Send)]
impl PreKeysStore for Keys {
    async fn last_pre_key_id(&self) -> Kept<u32> { Ok(self.mine("once")?.unwrap_or(0)) }
    async fn last_signed_pre_key_id(&self) -> Kept<u32> { Ok(self.mine("signed")?.unwrap_or(0)) }
    async fn last_pq_pre_key_id(&self) -> Kept<u32> { Ok(self.mine("kyber")?.unwrap_or(0)) }
    async fn set_last_pre_key_id(&mut self, id: u32) -> Kept<()> { self.set_mine("once", &id) }
    async fn set_last_signed_pre_key_id(&mut self, id: u32) -> Kept<()> { self.set_mine("signed", &id) }
    async fn set_last_pq_pre_key_id(&mut self, id: u32) -> Kept<()> { self.set_mine("kyber", &id) }
    async fn active_signed_prekey_id(&self) -> Kept<Option<SignedPreKeyId>> { Ok(self.mine::<u32>("signed-now")?.map(Into::into)) }
    async fn active_last_resort_kyber_prekey_id(&self) -> Kept<Option<KyberPreKeyId>> { Ok(self.mine::<u32>("kyber-now")?.map(Into::into)) }
    async fn set_active_signed_prekey_id(&mut self, id: SignedPreKeyId) -> Kept<()> { self.set_mine("signed-now", &u32::from(id)) }
    async fn set_active_last_resort_kyber_prekey_id(&mut self, id: KyberPreKeyId) -> Kept<()> { self.set_mine("kyber-now", &u32::from(id)) }
    async fn last_prekey_rotation(&self) -> Kept<Option<DateTime<Utc>>> { Ok(self.mine::<i64>("rotated")?.and_then(|t| DateTime::from_timestamp(t, 0))) }
    async fn set_last_prekey_rotation(&mut self, at: DateTime<Utc>) -> Kept<()> { self.set_mine("rotated", &at.timestamp()) }
    async fn mark_stale_one_time_ec_pre_keys(&mut self, since: DateTime<Utc>) -> Kept<()> { self.stale(Key::Once, since) }
    async fn delete_all_stale_one_time_ec_pre_keys(&mut self, before: DateTime<Utc>, keep: usize) -> Kept<()> { self.drop_stale(Key::Once, before, keep) }
}

#[async_trait(?Send)]
impl SenderKeyStore for Keys {
    async fn store_sender_key(&mut self, a: &ProtocolAddress, distribution: Uuid, record: &SenderKeyRecord) -> Kept<()> {
        self.db().prepare_cached("INSERT OR REPLACE INTO sender VALUES(?, ?, ?, ?, ?)").map_err(bad)?
            .execute(params![self.who(), a.name(), u32::from(a.device_id()), &distribution.as_bytes()[..], record.serialize()?]).map(|_| ()).map_err(bad)
    }
    async fn load_sender_key(&mut self, a: &ProtocolAddress, distribution: Uuid) -> Kept<Option<SenderKeyRecord>> {
        let found: Option<Vec<u8>> = self.db().prepare_cached("SELECT record FROM sender WHERE who = ? AND address = ? AND device = ? AND distribution = ?").map_err(bad)?
            .query_row(params![self.who(), a.name(), u32::from(a.device_id()), &distribution.as_bytes()[..]], |r| r.get(0)).optional().map_err(bad)?;
        found.map(|b| SenderKeyRecord::deserialize(&b)).transpose()
    }
}
impl ProtocolStore for Keys {}
