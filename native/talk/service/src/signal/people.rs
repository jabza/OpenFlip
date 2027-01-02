//! Who is who at Signal: names, numbers, and whether somebody has Signal at all
use super::{Me, Signal, hear::Head, key, join, whom};
use crate::net::{Facts, Said};
use libsignal_service::proto::{ReceiptMessage, TypingMessage, receipt_message, typing_message};
use libsignal_service::protocol::{Aci, E164, ServiceId};
use libsignal_service::profile_cipher::ProfileCipher;
use libsignal_service::push_service::ServiceError;
use libsignal_service::session_store::SessionStoreExt;
use libsignal_service::websocket::directory::LookupRequest;
use libsignal_service::zkgroup::profiles::ProfileKey;
use rusqlite::{OptionalExtension, params};
use std::rc::Rc;
use std::time::Duration;
use tokio::task::spawn_local;
use tokio::time::{sleep, timeout};

const FRESH: i64 = 24 * 3600;
const FOUND: i64 = 30 * 24 * 3600; // Each new question counts, and there are only so many.
const TOGETHER: Duration = Duration::from_millis(400);

impl Signal {
    fn text_of(&self, who: &str, field: &str) -> Option<String> {
        let found: rusqlite::Result<Option<Option<String>>> = self.keys.db().prepare_cached(&format!("SELECT {field} FROM person WHERE key = ?")).and_then(|mut q| q.query_row([who], |r| r.get(0)).optional());
        found.ok().flatten().flatten().filter(|t| !t.is_empty())
    }
    pub fn name_of(&self, who: &str) -> Option<String> { if self.is_me(who) { return self.me().map(|m| m.name.clone()); } self.text_of(who, "name").or_else(|| self.text_of(who, "number")) }
    pub fn blocked(&self, who: &str) -> bool { self.keys.db().query_row("SELECT blocked FROM person WHERE key = ?", [who], |r| r.get(0)).unwrap_or(false) }
    pub fn profile_of(&self, who: &str) -> Option<ProfileKey> {
        let found: Option<Vec<u8>> = self.keys.db().query_row("SELECT profile FROM person WHERE key = ?", [who], |r| r.get(0)).ok().flatten();
        found.and_then(|b| b.try_into().ok()).map(ProfileKey::create)
    }

    /// The address of a number and that of an account turned out to be one person.
    pub fn is_also(&self, who: &str, pni: &str) -> Option<Said> {
        if who == pni || self.text_of(who, "pni").as_deref() == Some(pni) { return None; }
        let (number, name) = (self.text_of(pni, "number").unwrap_or_default(), self.text_of(who, "name").unwrap_or_default());
        let db = self.keys.db();
        let found: i64 = db.query_row("SELECT found FROM person WHERE key = ?", [pni], |r| r.get(0)).unwrap_or(0);
        let done = db.execute("INSERT INTO person(key, pni, number, found) VALUES(?1, ?2, nullif(?3, ''), ?4) ON CONFLICT DO UPDATE SET pni = ?2, number = coalesce(nullif(?3, ''), number), found = max(found, ?4)", params![who, pni, number, found])
            .and_then(|_| db.execute("DELETE FROM person WHERE key = ?", [pni]));
        if let Err(e) = done { log::error!("{e}"); }
        Some(Said::Person { key: who.into(), name, number, also: pni.into() })
    }

    /// The key that opens somebody's name. They send it along with what they write.
    pub fn learn_profile(&self, who: &str, profile: Option<&Vec<u8>>) {
        let Some(profile) = profile.filter(|p| p.len() == 32) else { return };
        if self.is_me(who) { return; }
        let new = self.keys.db().execute("INSERT INTO person(key, profile) VALUES(?1, ?2) ON CONFLICT DO UPDATE SET profile = ?2, fetched = 0 WHERE profile IS NOT ?2", params![who, profile]).unwrap_or(0) > 0;
        if new { self.wonder(who); }
    }
    /// Their name is wanted, or a newer one.
    pub fn wonder(&self, who: &str) {
        let old: bool = self.keys.db().query_row("SELECT profile IS NOT NULL AND abs(? - fetched) > ? FROM person WHERE key = ?", params![crate::app::now(), FRESH, who], |r| r.get(0)).unwrap_or(false);
        if !old || self.asked.borrow().iter().any(|a| a == who) { return; }
        self.asked.borrow_mut().push_back(who.into());
        self.ask.notify_one();
    }

    /// One name after the other, since a group may bring a hundred
    pub async fn look_up_names(self: Rc<Self>) {
        loop {
            let next = self.asked.borrow().front().cloned();
            let (Some(who), Some(_)) = (next, self.line()) else {
                tokio::select! { _ = self.ask.notified() => {} _ = sleep(Duration::from_secs(20)), if !self.asked.borrow().is_empty() => {} }
                continue;
            };
            match self.look_up(&who).await {
                Err(ServiceError::RateLimitExceeded { retry_after }) => { sleep(Duration::from_secs(retry_after.map_or(60, |d| d.num_seconds().clamp(5, 3600)) as u64)).await; continue; }
                Err(e) if matches!(join::trouble(&e), crate::net::Trouble::NoNetwork) => { sleep(Duration::from_secs(5)).await; continue; }
                Err(e) => log::info!("a name: {}", join::plain(&e)),
                Ok(()) => {}
            }
            self.asked.borrow_mut().retain(|a| *a != who);
            sleep(Duration::from_millis(100)).await;
        }
    }

    async fn look_up(&self, who: &str) -> Result<(), ServiceError> {
        let (Some(line), Some(ServiceId::Aci(aci)), Some(profile)) = (self.line(), whom(who), self.profile_of(who)) else { return Ok(()) };
        let found = timeout(Duration::from_secs(20), line.id().retrieve_profile_by_id(aci, Some(profile))).await.unwrap_or(Err(ServiceError::Timeout { reason: "no answer" }));
        let now = crate::app::now();
        // Not asked again before tomorrow, also if it can't be read.
        if !matches!(&found, Err(e) if join::trouble(e) == crate::net::Trouble::NoNetwork || matches!(e, ServiceError::RateLimitExceeded { .. })) { let _ = self.keys.db().execute("UPDATE person SET fetched = ? WHERE key = ?", params![now, who]); }
        let Ok(p) = ProfileCipher::new(profile).decrypt(found?) else { return Ok(()) };
        let clean = |s: String| s.replace(['\n', '\r'], " ").trim().to_string();
        let name = clean(p.name.map(|n| n.to_string()).unwrap_or_default());
        let about = clean(format!("{} {}", p.about_emoji.unwrap_or_default(), p.about.unwrap_or_default()));
        let (was_name, was_about) = (self.text_of(who, "name").unwrap_or_default(), self.text_of(who, "about").unwrap_or_default());
        let _ = self.keys.db().execute("UPDATE person SET name = ?, about = ? WHERE key = ?", params![name, about, who]);
        if name != was_name && !name.is_empty() { self.voice.say(Said::Person { key: who.into(), name, number: String::new(), also: String::new() }); }
        if about != was_about { self.voice.say(Said::Chat(Box::new(Facts { key: who.into(), about: Some(about), ..Facts::default() }))); }
        Ok(())
    }

    /// The owner looks at a chat, or at who is in it.
    pub async fn about(self: &Rc<Self>, chat: &str) {
        if chat.starts_with("g:") { return self.look_at_group(chat).await; }
        self.wonder(chat);
        let (Some(me), Some(who)) = (self.me(), whom(chat)) else { return };
        let (safety, timer) = (self.keys.compute_safety_number(&me.aci().into(), &who).await.ok(), self.keys.db().query_row("SELECT timer FROM person WHERE key = ?", [chat], |r| r.get(0)).ok());
        self.voice.say(Said::Chat(Box::new(Facts { key: chat.into(), callable: Some(true), safety, vanish: timer, about: self.text_of(chat, "about"), ..Facts::default() })));
    }

    /// Whether a number has Signal. Its servers look it up in a closed room and don't keep it.
    /// Only those who were written to already show their account. The others show their number's address.
    pub async fn find(&self, number: &str) -> Result<Option<String>, ()> { self.find_all(&[number.to_string()]).await.map(|mut all| all.pop().flatten()) }

    pub async fn find_all(&self, numbers: &[String]) -> Result<Vec<Option<String>>, ()> {
        let recently = |n: &String| self.keys.db().query_row("SELECT key FROM person WHERE number = ? AND found > ?", params![n, crate::app::now() - FOUND], |r| r.get::<_, String>(0)).ok();
        let wanted: Vec<E164> = numbers.iter().filter(|n| recently(n).is_none()).filter_map(|n| n.parse().ok()).collect();
        if wanted.is_empty() { return Ok(numbers.iter().map(recently).collect()); }
        let Some(line) = self.line() else { return Err(()) };
        let known: Vec<(String, Vec<u8>)> = {
            let db = self.keys.db();
            let all = db.prepare("SELECT key, profile FROM person WHERE profile IS NOT NULL AND key NOT LIKE 's:PNI:%'").and_then(|mut q| q.query_map([], |r| Ok((r.get(0)?, r.get(1)?))).and_then(Iterator::collect));
            all.unwrap_or_default()
        };
        let known = known.into_iter().filter_map(|(k, p)| match whom(&k)? { ServiceId::Aci(aci) => Some(libsignal_net::cdsi::AciAndAccessKey { aci, access_key: ProfileKey::create(p.try_into().ok()?).derive_access_key() }), _ => None }).collect();
        let request = LookupRequest { new_e164s: wanted, acis_and_access_keys: known, ..LookupRequest::default() };
        let found = match timeout(Duration::from_secs(40), line.id().discover_contacts(request)).await { Ok(Ok(f)) => f, Ok(Err(e)) => { log::warn!("finding a number: {}", join::plain(&e)); return Err(()) } Err(_) => return Err(()) };
        Ok(numbers.iter().map(|n| {
            let Some(id) = found.iter().find(|(f, _)| f.to_string() == *n).and_then(|f| f.1) else { return recently(n) };
            // Somebody who is known by both keeps the chat that they have.
            let who = self.keys.db().query_row("SELECT key FROM person WHERE pni = ?", [key(&id)], |r| r.get(0)).unwrap_or_else(|_| key(&id));
            if self.is_me(&who) { return Some(who); }
            if let Err(e) = self.keys.db().execute("INSERT INTO person(key, number, found) VALUES(?1, ?2, ?3) ON CONFLICT DO UPDATE SET number = ?2, found = ?3", params![who, n, crate::app::now()]) { log::error!("{e}"); }
            self.voice.say(Said::Person { key: who.clone(), name: String::new(), number: n.clone(), also: String::new() });
            Some(who)
        }).collect())
    }

    /// Says that it arrived. Those that come together are answered together.
    pub fn receipt(self: &Rc<Self>, head: &Head) {
        if !head.receipt { return; }
        let first = self.receipts.borrow().is_empty();
        self.receipts.borrow_mut().entry(head.from.clone()).or_default().push(head.at);
        if !first { return; }
        let s = self.clone();
        spawn_local(async move {
            sleep(TOGETHER).await;
            let all = std::mem::take(&mut *s.receipts.borrow_mut());
            for (who, at) in all { if !s.say_receipt(&who, receipt_message::Type::Delivery, at).await { log::info!("a receipt is lost"); } }
        });
    }
    pub async fn say_receipt(&self, who: &str, kind: receipt_message::Type, at: Vec<u64>) -> bool {
        let Some(id) = whom(who) else { return true };
        self.deliver_to(&id, ReceiptMessage { r#type: Some(kind as i32), timestamp: at }.into(), self.stamp(), false).await.is_ok()
    }

    pub async fn writes(&self, chat: &str) {
        let group = self.group(chat).and_then(|g| hex::decode(&g.id).ok());
        let message = TypingMessage { timestamp: Some(self.stamp()), action: Some(typing_message::Action::Started as i32), group_id: group };
        let at = message.timestamp.unwrap_or(0);
        for who in self.members(chat).iter().filter_map(|m| whom(m)) { let _ = self.deliver_to(&who, message.clone().into(), at, true).await; }
    }

    pub fn own_profile(&self) -> Option<(Rc<Me>, Aci, ProfileKey)> { let me = self.me()?; let (aci, key) = (me.aci(), ProfileKey::create(me.profile)); Some((me, aci, key)) }
}
