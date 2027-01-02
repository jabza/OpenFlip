// What goes out to WhatsApp. Each job is a line of words in the records until
// WhatsApp has it, so nothing that was done without a network is lost.
use std::sync::Arc;
use wacore::proto_helpers::MessageExt;
use wacore_binary::{Jid, JidExt};
use waproto::protobuf::MessageField;
use waproto::whatsapp::{self as wa, message::protocol_message::Type};
use whatsapp_rust::{Client, EditRequest, MessageId, MessageRef, ReceiptVisibility, SendOptions, SendRequest};
use whatsapp_rust::{ClearChatOptions, MediaDeletion, StarredMessages, SyncActionMessageRange, message_range};

pub type Trouble = Box<dyn std::error::Error + Send + Sync>;

/// A message, as WhatsApp finds it.
#[derive(Clone, Debug, PartialEq)]
pub struct Ref { pub chat: String, pub id: String, pub sender: String, pub mine: bool, pub at: i64 }

impl Ref {
    fn words(&self) -> String { format!("{}\n{}\n{}\n{}\n{}", self.chat, self.id, self.sender, self.mine as u8, self.at) }
    fn from<'a>(mut w: impl Iterator<Item = &'a str>) -> Option<Ref> {
        Some(Ref { chat: w.next()?.into(), id: w.next()?.into(), sender: w.next()?.into(), mine: w.next()? == "1", at: w.next()?.parse().ok()? })
    }
}

#[derive(Clone, Debug, PartialEq)]
pub enum Job {
    /// Visible to the others, or only to the owner's own devices
    Read { chat: String, sender: String, visible: bool, ids: Vec<String> },
    Heard { target: Ref, visible: bool },
    Mark { chat: String, what: String, on: bool, last: Option<Ref> },
    React { target: Ref, emoji: String },
    TakeBack(Ref),
    Hide(Ref),
    Edit { target: Ref, text: String },
    Star { target: Ref, on: bool },
    Clear { chat: String, last: Option<Ref> },
    Leave(String),
    Vanish { chat: String, seconds: u32 },
    /// The message with the poll is in the records, which add its secret later.
    Vote { target: Ref, options: Vec<String>, secret: Vec<u8> },
}

impl Job {
    pub fn words(&self) -> String {
        let last = |l: &Option<Ref>| l.as_ref().map(|l| format!("\n{}", l.words())).unwrap_or_default();
        match self {
            Job::Read { chat, sender, visible, ids } => format!("read\n{chat}\n{sender}\n{}\n{}", *visible as u8, ids.join(",")),
            Job::Heard { target, visible } => format!("heard\n{}\n{}", target.words(), *visible as u8),
            Job::Mark { chat, what, on, last: l } => format!("mark\n{chat}\n{what}\n{}{}", *on as u8, last(l)),
            Job::React { target, emoji } => format!("react\n{}\n{emoji}", target.words()),
            Job::TakeBack(target) => format!("takeback\n{}", target.words()),
            Job::Hide(target) => format!("hide\n{}", target.words()),
            Job::Edit { target, text } => format!("edit\n{}\n{text}", target.words()),
            Job::Star { target, on } => format!("star\n{}\n{}", target.words(), *on as u8),
            Job::Clear { chat, last: l } => format!("clear\n{chat}{}", last(l)),
            Job::Leave(chat) => format!("leave\n{chat}"),
            Job::Vanish { chat, seconds } => format!("vanish\n{chat}\n{seconds}"),
            Job::Vote { target, options, .. } => format!("vote\n{}\n{}", target.words(), options.join("\x1f")),
        }
    }

    pub fn from(words: &str) -> Option<Job> {
        let (word, rest) = words.split_once('\n')?;
        let mut w = rest.split('\n');
        let after = |n: usize| rest.splitn(n + 1, '\n').nth(n).map(str::to_string);
        Some(match word {
            "read" => Job::Read { chat: w.next()?.into(), sender: w.next()?.into(), visible: w.next()? == "1", ids: w.next()?.split(',').map(Into::into).collect() },
            "heard" => Job::Heard { target: Ref::from(&mut w)?, visible: w.next()? == "1" },
            "mark" => Job::Mark { chat: w.next()?.into(), what: w.next()?.into(), on: w.next()? == "1", last: Ref::from(w) },
            "react" => Job::React { target: Ref::from(&mut w)?, emoji: w.next()?.into() },
            "takeback" => Job::TakeBack(Ref::from(w)?),
            "hide" => Job::Hide(Ref::from(w)?),
            "edit" => Job::Edit { target: Ref::from(w)?, text: after(5)? },
            "star" => Job::Star { target: Ref::from(&mut w)?, on: w.next()? == "1" },
            "clear" => Job::Clear { chat: w.next()?.into(), last: Ref::from(w) },
            "leave" => Job::Leave(w.next()?.into()),
            "vanish" => Job::Vanish { chat: w.next()?.into(), seconds: w.next()?.parse().ok()? },
            "vote" => Job::Vote { target: Ref::from(w)?, options: after(5)?.split('\x1f').filter(|o| !o.is_empty()).map(Into::into).collect(), secret: vec![] },
            _ => return None,
        })
    }

    pub async fn run(self, client: &Arc<Client>) -> Result<(), Trouble> {
        match self {
            Job::Read { chat, sender, visible, ids } => {
                let ids: Vec<&str> = ids.iter().map(String::as_str).collect();
                let sender = (!sender.is_empty()).then(|| sender.parse::<Jid>()).transpose()?;
                client.mark_as_read_with_visibility(&chat.parse()?, sender.as_ref(), &ids, seen(visible)).await?;
            }
            Job::Heard { target, visible } => on(&target, async |r| {
                client.mark_message_played_with_visibility(r, seen(visible)).await?; Ok(())
            }).await?,
            Job::Mark { chat, what, on, last } => {
                let jid: Jid = chat.parse()?;
                let range = range(last.as_ref())?;
                let a = client.chat_actions();
                match (what.as_str(), on) {
                    ("archive", true) => a.archive_chat(&jid, range).await?,
                    ("archive", false) => a.unarchive_chat(&jid, range).await?,
                    ("pin", true) => a.pin_chat(&jid).await?,
                    ("pin", false) => a.unpin_chat(&jid).await?,
                    ("mute", true) => a.mute_chat(&jid).await?,
                    ("mute", false) => a.unmute_chat(&jid).await?,
                    ("unread", on) => a.mark_chat_as_read(&jid, !on, range).await?,
                    ("block", true) => client.blocking().block(&jid).await?,
                    ("block", false) => client.blocking().unblock(&jid).await?,
                    _ => {}
                }
            }
            Job::React { target, emoji } => on(&target, async |r| { client.send_reaction(r, &emoji).await?; Ok(()) }).await?,
            Job::TakeBack(target) => on(&target, async |r| { client.revoke_message(r).await?; Ok(()) }).await?,
            Job::Hide(target) => on(&target, async |r| { client.chat_actions().delete_message_for_me(r, true, Some(target.at)).await?; Ok(()) }).await?,
            Job::Edit { target, text } => on(&target, async |r| {
                let mut m = wa::Message::default();
                m.conversation = Some(text.clone());
                client.edit_message(EditRequest::new(r.clone(), m)).await?;
                Ok(())
            }).await?,
            Job::Star { target, on: star } => on(&target, async |r| {
                if star { client.chat_actions().star_message(r).await? } else { client.chat_actions().unstar_message(r).await? }
                Ok(())
            }).await?,
            Job::Clear { chat, last } => client.chat_actions().clear_chat_with_options(&chat.parse()?,
                ClearChatOptions::default().with_starred_messages(StarredMessages::Delete).with_media(MediaDeletion::Delete), range(last.as_ref())?).await?,
            Job::Leave(chat) => client.groups().leave(chat.parse::<Jid>()?).await?,
            Job::Vanish { chat, seconds } => {
                let jid: Jid = chat.parse()?;
                if jid.is_group() {
                    client.groups().set_ephemeral(&jid, seconds).await?;
                } else {
                    let mut p = wa::message::ProtocolMessage::default();
                    p.r#type = Some(Type::EPHEMERAL_SETTING);
                    p.ephemeral_expiration = Some(seconds);
                    let mut m = wa::Message::default();
                    m.protocol_message = MessageField::some(p);
                    client.send_message(jid, m).await?;
                }
            }
            Job::Vote { target, options, secret } => {
                client.polls().vote_raw(target.chat.parse::<Jid>()?, &target.id, &target.sender.parse()?, &secret, &options).await?;
            }
        }
        Ok(())
    }
}

fn seen(visible: bool) -> ReceiptVisibility { if visible { ReceiptVisibility::AccountPrivacy } else { ReceiptVisibility::SelfOnly } }

async fn on(target: &Ref, work: impl AsyncFnOnce(&MessageRef<'_>) -> Result<(), Trouble>) -> Result<(), Trouble> {
    let chat: Jid = target.chat.parse()?;
    let sender = (!target.sender.is_empty()).then(|| target.sender.parse::<Jid>()).transpose()?;
    work(&MessageRef::new(&chat, MessageId::new(&target.id)?, sender.as_ref(), target.mine)?).await
}

/// WhatsApp settles two devices' wishes by the newest message that each one knew.
fn range(last: Option<&Ref>) -> Result<Option<SyncActionMessageRange>, Trouble> {
    let Some(last) = last else { return Ok(None) };
    let chat: Jid = last.chat.parse()?;
    let sender = (!last.sender.is_empty()).then(|| last.sender.parse::<Jid>()).transpose()?;
    let r = MessageRef::new(&chat, MessageId::new(&last.id)?, sender.as_ref(), last.mine)?;
    Ok(Some(message_range(last.at, None, [(r, last.at)])))
}

pub async fn send(client: &Arc<Client>, chat: &str, id: &str, message: wa::Message, vanish: u32) -> Result<(), Trouble> {
    let mut options = SendOptions::default().with_message_id(MessageId::new(id)?);
    if vanish > 0 { options = options.with_ephemeral_expiration(vanish); }
    client.send(SendRequest::new(&chat.parse()?, message).with_options(options)).await?;
    Ok(())
}

/// The words of an answer carry a copy of what they answer.
pub fn answer(message: &mut wa::Message, id: &str, sender: &str, quoted: &wa::Message) {
    let mut c = wa::ContextInfo::default();
    c.stanza_id = Some(id.into());
    c.participant = Some(sender.into());
    c.quoted_message = MessageField::some(*quoted.prepare_for_quote());
    if let Some(text) = message.conversation.take() {
        let mut e = wa::message::ExtendedTextMessage::default();
        e.text = Some(text);
        message.extended_text_message = MessageField::some(e);
    }
    message.set_context_info(c);
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn jobs_survive_the_records() {
        let target = Ref { chat: "1@g.us".into(), id: "A1".into(), sender: "2@lid".into(), mine: false, at: 1700000000 };
        let own = Ref { sender: String::new(), mine: true, ..target.clone() };
        for job in [
            Job::Read { chat: "1@g.us".into(), sender: "2@lid".into(), visible: true, ids: vec!["A".into(), "B".into()] },
            Job::Heard { target: target.clone(), visible: false },
            Job::Mark { chat: "1@g.us".into(), what: "archive".into(), on: true, last: Some(target.clone()) },
            Job::Mark { chat: "1@g.us".into(), what: "pin".into(), on: false, last: None },
            Job::React { target: target.clone(), emoji: "👍".into() }, Job::React { target: target.clone(), emoji: String::new() },
            Job::TakeBack(own.clone()), Job::Hide(target.clone()), Job::Edit { target: own, text: "two\nlines".into() },
            Job::Star { target: target.clone(), on: true }, Job::Clear { chat: "1@g.us".into(), last: Some(target.clone()) },
            Job::Clear { chat: "1@g.us".into(), last: None }, Job::Leave("1@g.us".into()), Job::Vanish { chat: "1@g.us".into(), seconds: 86400 },
            Job::Vote { target, options: vec!["Curry".into(), "Pizza, big".into()], secret: vec![] },
        ] { assert_eq!(Job::from(&job.words()), Some(job)); }
        assert_eq!(Job::from("nonsense\nx"), None);
    }
}
