//! What the owner sends, and how it gets to everybody that it's for
use super::{Signal, files, hear::LONG, join, key, time, whom};
use crate::net::{Job, Mark, Out, Ref, Said, Trouble};
use crate::store::{Kind, Quote};
use futures::StreamExt;
use libsignal_service::AccountManager;
use libsignal_service::content::ContentBody;
use libsignal_service::proto::data_message::{self, Contact, Delete, Flags, PollVote, Reaction, contact, quote};
use libsignal_service::proto::{DataMessage, EditMessage, receipt_message};
use libsignal_service::protocol::ServiceId;
use libsignal_service::push_service::ServiceError;
use libsignal_service::sender::{AttachmentUploadError, MessageSenderError};
use libsignal_service::unidentified_access::UnidentifiedAccess;
use prost::Message;
use rusqlite::params;
use std::collections::HashSet;
use std::rc::Rc;
use std::time::{Duration, Instant};
use tokio::time::timeout;

const BODY: usize = 2000;      // Longer words go along as a file
const PATIENCE: Duration = Duration::from_secs(60);
const SIDE_BY_SIDE: usize = 4; // members of a group at once
const POLLS: u32 = 8;

/// Why something didn't get there
#[derive(Clone, Copy, PartialEq, Debug)]
pub enum Fate { Later, Never }

pub fn fate(e: &ServiceError) -> Fate {
    use ServiceError::*;
    match e {
        NotFoundError | UnregisteredRecipient | AttachmentTooLarge | UnsupportedContent | GroupsV2Error | ServerRejected | InvalidFrame { .. } => Fate::Never,
        UnhandledResponseCode { status, .. } if status.is_client_error() && !matches!(status.as_u16(), 408 | 409 | 428 | 429) => Fate::Never,
        _ => Fate::Later,
    }
}
fn sent(e: &MessageSenderError) -> Fate {
    match e {
        MessageSenderError::NotFound { .. } | MessageSenderError::UntrustedIdentity { .. } | MessageSenderError::NoMessagesToSend => Fate::Never,
        MessageSenderError::ServiceError(e) | MessageSenderError::AttachmentUploadError(AttachmentUploadError::ServiceError(e)) => fate(e),
        _ => Fate::Later,
    }
}

fn link(place: (f64, f64)) -> String { format!("https://maps.google.com/maps?q={:.6}%2C{:.6}", place.0, place.1) }

fn binary(who: &str) -> Option<(Vec<u8>, String)> { match whom(who)? { ServiceId::Aci(a) => { let id: uuid::Uuid = a.into(); Some((id.as_bytes().to_vec(), id.to_string())) } _ => None } }

fn answers(q: &Quote, me: &str) -> Option<data_message::Quote> {
    let (bytes, words) = binary(if q.sender.is_empty() { me } else { &q.sender })?;
    let (kind, name) = match q.kind { Kind::Photo | Kind::Sticker => ("image/jpeg", None), Kind::Video | Kind::Gif => ("video/mp4", None), Kind::Voice | Kind::Sound => ("audio/aac", None), Kind::File => ("application/octet-stream", Some(q.text.clone())), _ => ("", None) };
    Some(data_message::Quote {
        id: Some(time(&q.wid)), author_aci_binary: Some(bytes), author_aci: Some(words), text: (q.kind != Kind::File).then(|| q.text.clone()),
        attachments: if kind.is_empty() { vec![] } else { vec![data_message::quote::QuotedAttachment { content_type: Some(kind.into()), file_name: name, thumbnail: None }] },
        r#type: Some(if q.kind == Kind::Poll { quote::Type::Poll } else { quote::Type::Normal } as i32), ..Default::default()
    })
}

/// The words of a message as they travel, and what is too long for that
pub fn split(text: &str) -> (String, Option<String>) {
    if text.len() <= BODY { return (text.into(), None); }
    let mut end = BODY;
    while !text.is_char_boundary(end) { end -= 1; }
    (text[..end].into(), Some(text.into()))
}

/// What a message of the owner's says, apart from its file
pub fn words(out: &Out, me: &str) -> DataMessage {
    let mut d = DataMessage { quote: out.quote.as_ref().and_then(|q| answers(q, me)), ..DataMessage::default() };
    if out.forwarded.is_some() { d.flags = Some(Flags::Forward as u32); }
    match out.kind {
        Kind::Place => d.body = Some([out.text.as_str(), &link(out.place)].into_iter().filter(|s| !s.is_empty()).collect::<Vec<_>>().join("\n")),
        Kind::Person => {
            let name = contact::Name { given_name: Some(out.text.clone()), ..Default::default() };
            d.contact = vec![Contact { name: Some(name), number: vec![contact::Phone { value: Some(out.name.clone()), r#type: Some(contact::phone::Type::Mobile as i32), label: None }], ..Default::default() }];
        }
        Kind::Sticker => {}
        _ => d.body = Some(split(&out.text).0).filter(|b| !b.is_empty()),
    }
    d
}

impl Signal {
    /// What every message says: when, from whom, and that they may see the owner's name.
    pub fn message(&self, at: u64) -> DataMessage { DataMessage { timestamp: Some(at), profile_key: self.me().map(|m| m.profile.to_vec()), ..DataMessage::default() } }

    /// To all devices of one person
    pub async fn deliver_to(&self, who: &ServiceId, body: ContentBody, at: u64, online: bool) -> Result<(), Fate> {
        let line = self.line().ok_or(Fate::Later)?;
        let later = |e: ServiceError| { log::info!("sending: {}", super::join::plain(&e)); fate(&e) };
        let name = key(who);
        let access = match self.profile_of(&name) { Some(p) if matches!(who, ServiceId::Aci(_)) => Some(UnidentifiedAccess { key: p.derive_access_key().to_vec(), certificate: self.pass(&line).await.map_err(later)? }), _ => None };
        // Whoever wrote to the number is told that this is who has it.
        let asked: bool = self.keys.db().query_row("SELECT asked FROM person WHERE key = ?", [&name], |r| r.get(0)).unwrap_or(false);
        let mut sender = self.sender(&line).await.map_err(later)?;
        let began = Instant::now();
        match timeout(PATIENCE, sender.send_message(who, access.as_ref(), body, at, asked, online)).await {
            Ok(Ok(_)) => {
                if self.puzzle.borrow().as_ref().is_some_and(|p| p.0 == name) { self.puzzle.take(); self.voice.say(Said::Asks(false)); }
                Ok(())
            }
            Ok(Err(e)) => {
                let f = sent(&e);
                if let MessageSenderError::ProofRequired { token, options } = e {
                    log::warn!("Signal wants to know whether a person writes");
                    // One that was on its way when the puzzle was solved doesn't ask for another.
                    if options.iter().any(|o| o == "captcha") && self.solved_at.get().is_none_or(|t| t < began) { *self.puzzle.borrow_mut() = Some((name, token)); self.voice.say(Said::Asks(true)); }
                } else { log::info!("sending: {f:?}"); }
                Err(f)
            }
            Err(_) => Err(Fate::Later),
        }
    }

    /// To everybody in a chat. Those who have it already don't get it twice.
    pub async fn deliver(&self, chat: &str, body: ContentBody, at: u64) -> Result<(), Fate> {
        let all = self.members(chat);
        if chat.starts_with("g:") && !self.group(chat).is_some_and(|g| g.here) { return Err(Fate::Never); }
        let _ = self.keys.db().execute("INSERT OR REPLACE INTO sent VALUES(?, ?, ?)", params![at as i64, chat, body.clone().into_proto().encode_to_vec()]);
        let name = format!("{chat} {at}");
        let have: HashSet<String> = self.reached.borrow().get(&name).cloned().unwrap_or_default();
        let left = all.into_iter().filter(|w| !have.contains(w)).filter_map(|w| Some((whom(&w)?, w)));
        let results: Vec<(String, Result<(), Fate>)> = futures::stream::iter(left).map(|(id, w)| { let body = body.clone(); async move { (w, self.deliver_to(&id, body, at, false).await) } }).buffer_unordered(SIDE_BY_SIDE).collect().await;
        let later = results.iter().any(|r| r.1 == Err(Fate::Later));
        if later && chat.starts_with("g:") { self.reached.borrow_mut().entry(name).or_default().extend(results.into_iter().filter(|r| r.1.is_ok()).map(|r| r.0)); return Err(Fate::Later); }
        self.reached.borrow_mut().remove(&name);
        // In a group, somebody who left Signal isn't the owner's trouble.
        if later { Err(Fate::Later) } else if chat.starts_with("g:") || results.iter().all(|r| r.1.is_ok()) { Ok(()) } else { Err(Fate::Never) }
    }

    /// The owner has solved the puzzle.
    pub async fn solved(&self, words: &str) {
        let Some((_, token)) = self.puzzle.borrow().clone() else { return self.voice.say(Said::Asks(false)) };
        let done = match self.line() {
            Some(line) => timeout(PATIENCE, AccountManager::new(line.push.clone(), line.id(), None).submit_recaptcha_challenge(&token, join::bare(words))).await.map_or(Err(Trouble::NoNetwork), |r| r.map_err(|e| join::trouble(&e))),
            None => Err(Trouble::NoNetwork),
        };
        if done.is_ok() { self.puzzle.take(); self.solved_at.set(Some(Instant::now())); }
        if let Err(t) = done { self.voice.say(Said::Trouble(t)); }
        self.voice.say(Said::Asks(done.is_err()));
    }

    /// Where it goes, and how long it stays there
    fn addressed(&self, chat: &str, d: DataMessage, at: u64, vanish: i64) -> DataMessage {
        let base = self.message(at);
        let turn = if chat.starts_with("g:") { None } else { self.keys.db().query_row("SELECT turn FROM person WHERE key = ?", [chat], |r| r.get::<_, u32>(0)).ok().or(Some(1)) };
        DataMessage { timestamp: base.timestamp, profile_key: base.profile_key, group_v2: self.context(chat), expire_timer: (vanish > 0).then_some(vanish as u32), expire_timer_version: turn, ..d }
    }

    pub async fn send(self: &Rc<Self>, out: Out) {
        let (chat, wid) = (out.chat.clone(), out.wid.clone());
        let done = self.send_it(out).await;
        self.voice.say(match done {
            Ok(source) => Said::Sent { chat, was: wid.clone(), order: time(&wid) as i64, at: 0, wid, source },
            Err(f) => Said::NotSent { chat, wid, again: f == Fate::Later },
        });
    }

    async fn send_it(self: &Rc<Self>, out: Out) -> Result<Vec<u8>, Fate> {
        let me = self.me().map(|m| key(&m.aci().into())).ok_or(Fate::Later)?;
        if self.group(&out.chat).is_some_and(|g| g.invited && !g.here) { self.look_at_group(&out.chat).await; }
        let at = time(&out.wid);
        let (mut d, mut source) = (words(&out, &me), vec![]);
        if out.kind.has_file() {
            let pointer = self.upload(&out).await?;
            source = pointer.encode_to_vec();
            if out.kind == Kind::Sticker { d.body = None; }
            d.attachments.push(pointer);
        }
        if let (_, Some(long)) = split(&out.text) && !matches!(out.kind, Kind::Place | Kind::Person | Kind::Sticker) { d.attachments.push(self.upload_bytes(long.into_bytes(), files::about(LONG)).await?); }
        let d = self.addressed(&out.chat, d, at, out.vanish);
        self.deliver(&out.chat, d.into(), at).await.map(|_| source)
    }

    /// Something that was done here and that the others should know. Says whether that's over.
    pub async fn work(self: &Rc<Self>, job: Job) -> bool {
        let done = self.work_on(job).await;
        if let Err(f) = done { log::info!("a job: {f:?}"); }
        done != Err(Fate::Later)
    }

    async fn work_on(self: &Rc<Self>, job: Job) -> Result<(), Fate> {
        let told = |r: Result<(), ServiceError>| r.map_err(|e| { log::info!("a group: {}", super::join::plain(&e)); fate(&e) });
        let at = self.stamp();
        match job {
            Job::Read { list, visible: true, .. } => {
                let mut by: std::collections::BTreeMap<String, Vec<u64>> = Default::default();
                for (who, wid) in list { by.entry(who).or_default().push(time(&wid)); }
                for (who, mut times) in by { times.dedup(); if !self.say_receipt(&who, receipt_message::Type::Read, times).await { return Err(Fate::Later); } }
                Ok(())
            }
            Job::Heard { target, visible: true } => if self.say_receipt(&target.sender, receipt_message::Type::Viewed, vec![time(&target.wid)]).await { Ok(()) } else { Err(Fate::Later) },
            Job::Mark { chat, what: Mark::Block, on } => { self.keys.db().execute("INSERT INTO person(key, blocked) VALUES(?1, ?2) ON CONFLICT DO UPDATE SET blocked = ?2", params![chat, on]).map(|_| ()).map_err(|_| Fate::Later) }
            // These stay on the phone.
            Job::Read { .. } | Job::Heard { .. } | Job::Mark { .. } | Job::Hide(_) | Job::Clear(_) => Ok(()),
            Job::React { target, emoji, was } => {
                let (bytes, words) = self.author(&target).ok_or(Fate::Never)?;
                let gone = emoji.is_empty();
                let r = Reaction { emoji: Some(if gone { was } else { emoji }), remove: Some(gone), target_author_aci: Some(words), target_author_aci_binary: Some(bytes), target_sent_timestamp: Some(time(&target.wid)) };
                self.say(&target.chat, DataMessage { reaction: Some(r), required_protocol_version: Some(4), ..Default::default() }, at).await
            }
            Job::TakeBack(t) => {
                let d = if t.sender.is_empty() { DataMessage { delete: Some(Delete { target_sent_timestamp: Some(time(&t.wid)) }), ..Default::default() } }
                    else { DataMessage { admin_delete: Some(data_message::AdminDelete { target_author_aci_binary: Some(self.author(&t).ok_or(Fate::Never)?.0), target_sent_timestamp: Some(time(&t.wid)) }), ..Default::default() } };
                self.say(&t.chat, d, at).await
            }
            Job::Edit { target, text, wid, .. } => {
                let (at, first) = (time(&wid), time(&target.wid));
                // Its file goes along, or it would be gone.
                let was = self.keys.db().query_row("SELECT body FROM sent WHERE at = ?", [first as i64], |r| r.get::<_, Vec<u8>>(0)).ok();
                let mut d = was.and_then(|b| libsignal_service::proto::Content::decode(b.as_slice()).ok()?.content).and_then(|c| match c { libsignal_service::proto::content::Content::DataMessage(d) => Some(d), _ => None }).unwrap_or_default();
                let (body, long) = split(&text);
                d.attachments.retain(|a| a.content_type() != LONG);
                if let Some(long) = long { d.attachments.push(self.upload_bytes(long.into_bytes(), files::about(LONG)).await?); }
                d.body = Some(body);
                let vanish = d.expire_timer() as i64;
                let d = self.addressed(&target.chat, d, at, vanish);
                self.deliver(&target.chat, EditMessage { target_sent_timestamp: Some(first), data_message: Some(d) }.into(), at).await
            }
            Job::Vote { target, options } => {
                let count = format!("votes {} {}", target.sender, target.wid);
                let n = self.keys.fact::<u32>(&count).ok().flatten().unwrap_or(0) + 1;
                let _ = self.keys.set(&count, &n);
                let v = PollVote { target_author_aci_binary: Some(self.author(&target).ok_or(Fate::Never)?.0), target_sent_timestamp: Some(time(&target.wid)), option_indexes: options.iter().map(|o| *o as u32).collect(), vote_count: Some(n) };
                self.say(&target.chat, DataMessage { poll_vote: Some(v), required_protocol_version: Some(POLLS), ..Default::default() }, at).await
            }
            Job::Vanish { chat, seconds } if chat.starts_with("g:") => told(self.change(&chat, |ops, _, _| async move {
                Ok(libsignal_service::proto::group_change::Actions { modify_disappearing_message_timer: Some(ops.build_modify_disappearing_messages_timer_action(seconds as u32, &mut rand::rng())), ..Default::default() })
            }).await),
            Job::Vanish { chat, seconds } => {
                let _ = self.keys.db().execute("INSERT INTO person(key, timer, turn) VALUES(?1, ?2, 2) ON CONFLICT DO UPDATE SET timer = ?2, turn = turn + 1 WHERE timer <> ?2", params![chat, seconds]);
                let d = self.addressed(&chat, DataMessage { flags: Some(Flags::ExpirationTimerUpdate as u32), ..Default::default() }, at, seconds);
                self.deliver(&chat, d.into(), at).await?;
                let text = crate::read::news::of(crate::read::news::VANISH, &[seconds.to_string()]);
                self.voice.say(Said::Message { chat, new: Box::new(super::hear::line(at.to_string(), "", at, text)), old: false });
                Ok(())
            }
            Job::Name { chat, name } => told(self.change(&chat, |ops, _, _| {
                let title = ops.build_modify_title_action(&name, &mut rand::rng());
                async move { Ok(libsignal_service::proto::group_change::Actions { modify_title: Some(title), ..Default::default() }) }
            }).await),
            Job::Add { chat, number } => told(self.add_to(&chat, &number).await),
            Job::Remove { chat, who } => told(self.remove_from(&chat, &who).await),
            Job::Leave(chat) => { let me = self.me().map(|m| key(&m.aci().into())).ok_or(Fate::Later)?; told(self.remove_from(&chat, &me).await) }
        }
    }

    fn author(&self, t: &Ref) -> Option<(Vec<u8>, String)> { binary(&if t.sender.is_empty() { key(&self.me()?.aci().into()) } else { t.sender.clone() }) }

    /// Something that isn't a line in the chat by itself
    async fn say(&self, chat: &str, d: DataMessage, at: u64) -> Result<(), Fate> { let d = self.addressed(chat, d, at, 0); self.deliver(chat, d.into(), at).await }
}

