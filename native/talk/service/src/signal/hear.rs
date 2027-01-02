//! What the others send, in the words of the records
use super::{Signal, groups, key};
use crate::net::{Facts, Said};
use crate::read::{self, news};
use crate::store::{Kind, New, Quote, State};
use libsignal_service::proto::content::Content as Body;
use libsignal_service::proto::data_message::{Flags, quote};
use libsignal_service::proto::{AttachmentPointer, Content, DataMessage, attachment_pointer, body_range, receipt_message, typing_message};
use libsignal_service::protocol::DecryptionErrorMessage;
use prost::Message;
use serde::{Deserialize, Serialize};
use std::rc::Rc;
use uuid::Uuid;

/// Who sent it and when, as the envelope says
#[derive(Clone, Debug, Default, Serialize, Deserialize)]
pub struct Head { pub from: String, pub device: u32, pub at: u64, pub server: u64, pub receipt: bool, pub number: bool, pub pni: Option<String> }

pub const LONG: &str = "text/x-signal-plain";
const PARTS: usize = 32;
const NEWEST: u32 = 8; // of the kinds of message that this knows, ProtocolVersion::Current

pub fn aci(binary: Option<&Vec<u8>>, words: Option<&String>) -> Option<String> {
    let id = binary.and_then(|b| Uuid::from_slice(b).ok()).or_else(|| words.and_then(|w| Uuid::parse_str(w).ok()))?;
    Some(format!("s:{id}"))
}

/// All names that a message may have here, one for each of its parts
pub fn parts(at: u64) -> Vec<String> { (1..=PARTS).map(|n| part(at, n)).collect() }
fn part(at: u64, n: usize) -> String { if n == 1 { at.to_string() } else { format!("{at}/{n}") } }

fn kind_of(p: &AttachmentPointer) -> Kind {
    let (kind, flags) = (p.content_type().to_ascii_lowercase(), p.flags());
    let has = |f: attachment_pointer::Flags| flags & f as u32 != 0;
    match kind.split('/').next().unwrap_or("") {
        "image" if matches!(kind.as_str(), "image/jpeg" | "image/jpg" | "image/png" | "image/webp") => Kind::Photo,
        "video" => if has(attachment_pointer::Flags::Gif) { Kind::Gif } else { Kind::Video },
        "audio" => if has(attachment_pointer::Flags::VoiceMessage) { Kind::Voice } else { Kind::Sound },
        _ => Kind::File,
    }
}

fn with_file(p: &AttachmentPointer, kind: Kind) -> New {
    let (w, h) = (p.width() as i64, p.height() as i64);
    New {
        kind, source: p.encode_to_vec(), bytes: p.size() as i64, seconds: p.audio_duration_seconds().round() as i64, name: p.file_name().replace(['\n', '/'], " "),
        size: match kind { Kind::Sticker => read::fit_sticker(w, h), k if k.seen() => read::fit(w, h), _ => (0, 0) }, ..New::default()
    }
}

/// A place is sent as a link to a map, and often a picture of the map beside it.
fn place(text: &str) -> Option<((f64, f64), String)> {
    let start = text.find("https://maps.google.com/").or_else(|| text.find("https://maps.apple.com/"))?;
    let link = text[start..].split_whitespace().next()?;
    let query = link.split_once('?')?.1;
    let value = query.split('&').find_map(|p| p.strip_prefix("q=").or_else(|| p.strip_prefix("ll=")))?.replace("%2C", ",").replace("%2c", ",");
    let (a, b) = value.split_once(',')?;
    let at = (a.parse::<f64>().ok()?, b.parse::<f64>().ok()?);
    let rest = text.replacen(link, "", 1);
    (at.0.abs() <= 90. && at.1.abs() <= 180. && !rest.contains("http")).then(|| (at, rest.trim().to_string()))
}

/// Names take the place of the signs that stand for people. Says too whether the owner is one.
pub fn names(d: &DataMessage, me: &str, name: &dyn Fn(&str) -> Option<String>) -> (String, bool) {
    let (text, mut mine) = (d.body(), false);
    let mut people: Vec<(u32, u32, String)> = d.body_ranges.iter().filter_map(|r| {
        let who = match r.associated_value.as_ref()? {
            body_range::AssociatedValue::MentionAci(a) => aci(None, Some(a)),
            body_range::AssociatedValue::MentionAciBinary(b) => aci(Some(b), None),
            _ => None,
        }?;
        mine |= who == me;
        Some((r.start(), r.length(), format!("@{}", name(&who).unwrap_or_default())))
    }).collect();
    if people.is_empty() { return (text.into(), false); }
    // They count in UTF-16.
    let mut units: Vec<u16> = text.encode_utf16().collect();
    people.sort_by_key(|p| std::cmp::Reverse(p.0));
    for (start, length, name) in people {
        let (from, to) = (start as usize, start as usize + length as usize);
        if to <= units.len() { units.splice(from..to, name.encode_utf16()); }
    }
    (String::from_utf16_lossy(&units), mine)
}

fn answers(q: &libsignal_service::proto::data_message::Quote, me: &str) -> Option<Quote> {
    let who = aci(q.author_aci_binary.as_ref(), q.author_aci.as_ref())?;
    let first = q.attachments.first().map(|a| (a.content_type().to_string(), a.file_name().to_string()));
    let kind = match &first {
        _ if q.r#type() == quote::Type::Poll => Kind::Poll,
        Some((t, _)) if t.starts_with("image/") => Kind::Photo,
        Some((t, _)) if t.starts_with("video/") => Kind::Video,
        Some((t, _)) if t.starts_with("audio/") => Kind::Voice,
        Some((t, _)) if t != LONG => Kind::File,
        _ => Kind::Words,
    };
    let text = if kind == Kind::File && q.text().is_empty() { first.map(|f| f.1).unwrap_or_default() } else { read::quote(q.text()) };
    Some(Quote { wid: q.id().to_string(), sender: if who == me { String::new() } else { who }, kind, text })
}

/// A message, as one line in the chat, or as several if it has several files
pub fn message(d: &DataMessage, head: &Head, me: &str, name: &dyn Fn(&str) -> Option<String>) -> Vec<New> {
    let (text, mentions) = names(d, me, name);
    let once = d.is_view_once();
    let files: Vec<&AttachmentPointer> = d.attachments.iter().filter(|a| a.content_type() != LONG).take(PARTS).collect();
    let mut all = if let Some(s) = &d.sticker {
        s.data.as_ref().map(|p| New { text: s.emoji().into(), ..with_file(p, Kind::Sticker) }).into_iter().collect()
    } else if let Some(p) = &d.poll_create {
        vec![New { kind: Kind::Poll, text: read::words(p.question()), many: p.allow_multiple(), options: p.options.iter().take(12).map(|o| (o.clone(), 0, false)).collect(), ..New::default() }]
    } else if let Some((place, rest)) = place(&text).filter(|_| files.len() <= 1 && !once) {
        vec![New { kind: Kind::Place, place, text: rest, ..New::default() }]
    } else if !files.is_empty() {
        // The words stand below the first one.
        files.iter().enumerate().map(|(i, p)| New { text: if i == 0 { read::words(&text) } else { String::new() }, once: once && kind_of(p).seen(), ..with_file(p, kind_of(p)) }).collect()
    } else if !d.contact.is_empty() {
        d.contact.iter().take(PARTS).map(|c| {
            let n = c.name.clone().unwrap_or_default();
            let whole = [n.prefix(), n.given_name(), n.middle_name(), n.family_name(), n.suffix()].into_iter().filter(|s| !s.is_empty()).collect::<Vec<_>>().join(" ");
            let whole = if !n.nickname().is_empty() { n.nickname().into() } else if whole.is_empty() { c.organization().into() } else { whole };
            New { kind: Kind::Person, text: whole.replace('\n', " "), name: c.number.first().map(|p| crate::number::plain(p.value())).unwrap_or_default(), ..New::default() }
        }).collect()
    } else if !text.trim().is_empty() {
        vec![New { text: read::words(&text), ..New::default() }]
    } else if d.required_protocol_version() > NEWEST || d.payment.is_some() || d.gift_badge.is_some() || once {
        vec![New { kind: Kind::Unknown, ..New::default() }]
    } else { vec![] };
    for (i, n) in all.iter_mut().enumerate() {
        (n.wid, n.sender, n.order, n.at) = (part(head.at, i + 1), head.from.clone(), head.server as i64, (head.server / 1000) as i64);
        n.forwarded = d.flags() & Flags::Forward as u32 != 0;
        n.vanish = d.expire_timer() as i64;
        if i == 0 { n.mentions = mentions; n.quote = d.quote.as_ref().and_then(|q| answers(q, me)); }
    }
    all
}

/// A line that says what happened, by somebody
pub fn line(wid: String, sender: &str, server: u64, text: String) -> New {
    New { wid, sender: sender.into(), order: server as i64, at: (server / 1000) as i64, kind: Kind::News, text, ..New::default() }
}

impl Signal {
    pub fn unreadable(&self, who: &str, at: i64) -> Said {
        Said::Message { chat: who.into(), new: Box::new(New { kind: Kind::Unknown, ..line(at.to_string(), who, at as u64, String::new()) }), old: false }
    }

    pub async fn hear(self: &Rc<Self>, head: Head, content: Content) -> Vec<Said> {
        let Some(me) = self.me().map(|m| key(&m.aci().into())) else { return vec![] };
        // What the owner's own other devices say. There are none.
        if head.from.is_empty() || self.is_me(&head.from) { return vec![]; }
        let mut said = vec![];
        if let Some(pni) = &head.pni { said.extend(self.is_also(&head.from, pni)); }
        if let Err(e) = self.keys.db().execute("INSERT INTO person(key, asked) VALUES(?1, ?2) ON CONFLICT DO UPDATE SET asked = ?2 WHERE asked <> ?2", rusqlite::params![head.from, head.number]) { log::error!("{e}"); }
        if let Ok(Some(moved)) = self.keys.fact::<String>("moved") {
            let _ = self.keys.db().execute("DELETE FROM fact WHERE name = 'moved'", []);
            said.push(Said::Message { chat: format!("s:{moved}"), new: Box::new(line(format!("{}/safety", head.at), &format!("s:{moved}"), head.server.saturating_sub(1), news::of(news::SAFETY, &[]))), old: false });
        }
        if self.blocked(&head.from) { return said; }
        match content.content {
            Some(Body::DataMessage(d)) => self.hear_data(&head, &me, d, &mut said).await,
            Some(Body::EditMessage(e)) => if let Some(mut d) = e.data_message {
                let chat = self.chat_of(&head, &d).await;
                self.learn_profile(&head.from, d.profile_key.as_ref());
                self.whole_text(&mut d).await;
                let (text, _) = names(&d, &me, &|w| self.name_of(w));
                said.push(Said::Edit { chat, wid: e.target_sent_timestamp.unwrap_or(0).to_string(), by: head.from.clone(), text: read::words(&text), new: head.at.to_string() });
                self.receipt(&head);
            },
            Some(Body::ReceiptMessage(r)) => {
                let wids: Vec<String> = r.timestamp.iter().map(u64::to_string).collect();
                let state = if r.r#type() == receipt_message::Type::Delivery { State::Delivered } else { State::Read };
                if r.r#type() == receipt_message::Type::Viewed { said.extend(wids.iter().map(|w| Said::HeardIt { chat: String::new(), wid: w.clone() })); }
                said.push(Said::Receipt { chat: String::new(), wids, who: head.from, state });
            }
            Some(Body::TypingMessage(t)) => {
                let chat = match &t.group_id { Some(id) => self.group_called(id), None => Some(head.from.clone()) };
                if let Some(chat) = chat { said.push(Said::Writes { chat, who: head.from, on: t.action() == typing_message::Action::Started }); }
            }
            Some(Body::DecryptionErrorMessage(b)) => if let Ok(e) = DecryptionErrorMessage::try_from(b.as_ref()) { self.say_again(&head.from, head.device, &e).await; },
            Some(Body::CallMessage(m)) => said.extend(self.hear_call(&head, m).await),
            Some(Body::NullMessage(_)) | Some(Body::SyncMessage(_)) | Some(Body::StoryMessage(_)) | None => {}
        }
        said
    }

    /// The chat that it belongs to. One with somebody new is told about.
    async fn chat_of(self: &Rc<Self>, head: &Head, d: &DataMessage) -> String {
        match d.group_v2.as_ref().and_then(|g| g.master_key.as_ref()).filter(|k| k.len() == 32) { Some(k) => format!("g:{}", hex::encode(k)), None => head.from.clone() }
    }

    async fn hear_data(self: &Rc<Self>, head: &Head, me: &str, mut d: DataMessage, said: &mut Vec<Said>) {
        let chat = self.chat_of(head, &d).await;
        self.learn_profile(&head.from, d.profile_key.as_ref());
        if let Some(g) = &d.group_v2 {
            if g.master_key.as_ref().is_none_or(|k| k.len() != 32) { return; }
            said.extend(self.know_group(&chat, g.revision(), None).await);
            // Somebody who isn't in it can't write into it.
            if self.group(&chat).is_some_and(|k| k.here && !k.has(&head.from) && g.group_change.is_none()) { return; }
            if let Some(change) = &g.group_change { said.extend(groups::told(&chat, change, me, head).into_iter().map(|n| Said::Message { chat: chat.clone(), new: Box::new(n), old: false })); }
        } else if self.met.borrow_mut().insert(chat.clone()) {
            said.push(Said::Chat(Box::new(Facts { key: chat.clone(), callable: Some(true), ..Facts::default() })));
        }
        if d.flags() & Flags::ProfileKeyUpdate as u32 != 0 { return; }
        if d.group_v2.is_none() { said.extend(self.timer(head, &d)); }
        self.receipt(head);
        if d.flags() & Flags::ExpirationTimerUpdate as u32 != 0 || d.story_context.is_some() { return; }
        // It was asked for once more, so a line may say already that it couldn't be read.
        if self.keys.db().query_row("DELETE FROM missed WHERE who = ? AND at = ? RETURNING said", rusqlite::params![head.from, head.at as i64], |r| r.get::<_, bool>(0)).unwrap_or(false) {
            said.push(Said::Erased { chat: head.from.clone(), wids: vec![head.at.to_string()] });
        }
        let by = Some(head.from.clone());
        if let Some(r) = &d.reaction {
            let emoji = if r.remove() { String::new() } else { r.emoji().to_string() };
            if let Some(author) = reaction_author(r) { said.push(Said::React { chat, wid: r.target_sent_timestamp().to_string(), author: Some(if author == me { String::new() } else { author }), who: head.from.clone(), emoji, at: head.at as i64 }); }
        } else if let Some(x) = &d.delete {
            said.push(Said::TookBack { chat, wids: parts(x.target_sent_timestamp()), by });
        } else if let Some(x) = &d.admin_delete {
            if !self.group(&chat).is_some_and(|g| g.admin(&head.from)) { return; }
            if let Some(author) = aci(x.target_author_aci_binary.as_ref(), None) { said.push(Said::TookBack { chat, wids: parts(x.target_sent_timestamp()), by: Some(if author == me { String::new() } else { author }) }); }
        } else if let Some(v) = &d.poll_vote {
            let options = v.option_indexes.iter().filter(|i| **i < 12).fold(0, |all, i| all | 1 << i);
            if let Some(author) = aci(v.target_author_aci_binary.as_ref(), None) { said.push(Said::Vote { chat, wid: v.target_sent_timestamp().to_string(), author: if author == me { String::new() } else { author }, who: head.from.clone(), options, at: v.vote_count() as i64 }); }
        } else if d.pin_message.is_some() {
            said.push(Said::Message { chat, new: Box::new(line(head.at.to_string(), &head.from, head.server, news::of(news::PINNED, &[]))), old: false });
        } else {
            self.whole_text(&mut d).await;
            said.extend(message(&d, head, me, &|w| self.name_of(w)).into_iter().map(|n| Said::Message { chat: chat.clone(), new: Box::new(n), old: false }));
        }
    }

    /// Very long words come as a file.
    async fn whole_text(&self, d: &mut DataMessage) {
        let Some(long) = d.attachments.iter().find(|a| a.content_type() == LONG) else { return };
        if let Some(text) = self.fetch_small(long).await.and_then(|b| String::from_utf8(b).ok()) { d.body = Some(text); }
    }

    /// How long messages stay in a chat of two. Each change has a number, so that an old one can't undo a newer.
    fn timer(&self, head: &Head, d: &DataMessage) -> Vec<Said> {
        let (seconds, turn) = (d.expire_timer() as i64, d.expire_timer_version().max(1) as i64);
        let changed = self.keys.db().execute("UPDATE person SET timer = ?2, turn = ?3 WHERE key = ?1 AND timer <> ?2 AND turn <= ?3", rusqlite::params![head.from, seconds, turn]).unwrap_or(0) > 0;
        if !changed { return vec![]; }
        let wid = if d.flags() & Flags::ExpirationTimerUpdate as u32 != 0 { head.at.to_string() } else { format!("{}/timer", head.at) };
        vec![
            Said::Chat(Box::new(Facts { key: head.from.clone(), vanish: Some(seconds), ..Facts::default() })),
            Said::Message { chat: head.from.clone(), new: Box::new(line(wid, &head.from, head.server.saturating_sub(1), news::of(news::VANISH, &[seconds.to_string()]))), old: false },
        ]
    }
}

fn reaction_author(r: &libsignal_service::proto::data_message::Reaction) -> Option<String> { aci(r.target_author_aci_binary.as_ref(), r.target_author_aci.as_ref()) }
