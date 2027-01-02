// What a message of FlipChat means for the screens. FlipChat has more than a
// hundred kinds, and most of them never reach a person.
use crate::store::{Kind, New, Quote};
use wacore::proto_helpers::MessageExt;
use waproto::codec;
use waproto::flipchat::{self as wa, message::protocol_message::Type};

pub const SMALL: (i64, i64) = (168, 126); // FC_SMALL_W and FC_SMALL_H
const TEXT: usize = 64 * 1024;

#[derive(Debug)]
pub enum What {
    Nothing,
    New(Box<New>),
    Edit { id: String, text: String },
    TakeBack(Box<wa::MessageKey>),
    React { to: Box<wa::MessageKey>, emoji: String },
    Vote(Box<wa::message::PollUpdateMessage>),
    Vanish(i64),
}

fn string(s: &Option<String>) -> String { s.as_deref().unwrap_or("").trim_end().to_string() }

/// Fits the small picture's place and keeps its shape. Small ones stay as they are.
pub fn fit(width: i64, height: i64) -> (i64, i64) {
    if width <= 0 || height <= 0 { return (0, 0); }
    let (w, h) = SMALL;
    if width <= w && height <= h { return (width, height); }
    if width * h > height * w { (w, (height * w / width).max(8)) } else { ((width * h / height).max(8), h) }
}

pub fn place(text: &str) -> String {
    let mut end = text.len().min(TEXT);
    while !text.is_char_boundary(end) { end -= 1; }
    text[..end].to_string()
}

/// The buttons, menus and cards that companies send have words in them too.
fn business(m: &wa::Message) -> Option<String> {
    use wa::message::buttons_response_message::Response;
    let some = |parts: &[&Option<String>]| {
        let all: Vec<&str> = parts.iter().filter_map(|p| p.as_deref()).map(str::trim).filter(|p| !p.is_empty()).collect();
        (!all.is_empty()).then(|| all.join("\n"))
    };
    if let Some(t) = m.template_message.as_option().and_then(|t| t.hydrated_template.as_option()) {
        return some(&[&t.hydrated_content_text, &t.hydrated_footer_text]);
    }
    if let Some(b) = m.buttons_message.as_option() { return some(&[&b.content_text, &b.footer_text]); }
    if let Some(l) = m.list_message.as_option() { return some(&[&l.title, &l.description, &l.footer_text]); }
    if let Some(i) = m.interactive_message.as_option() { return some(&[&i.body.text, &i.footer.text]); }
    if let Some(l) = m.list_response_message.as_option() { return some(&[&l.title]); }
    if let Some(t) = m.template_button_reply_message.as_option() { return some(&[&t.selected_display_text]); }
    if let Some(b) = m.buttons_response_message.as_option() {
        let Some(Response::SelectedDisplayText(text)) = &b.response else { return None };
        return Some(text.clone());
    }
    if let Some(e) = m.event_message.as_option() { return some(&[&e.name, &e.description, &e.location.name]); }
    if let Some(i) = m.group_invite_message.as_option() { return some(&[&i.group_name, &i.caption]); }
    None
}

pub fn poll(m: &wa::Message) -> Option<&wa::message::PollCreationMessage> {
    [&m.poll_creation_message, &m.poll_creation_message_v2, &m.poll_creation_message_v3, &m.poll_creation_message_v5]
        .into_iter().find_map(|p| p.as_option())
}

/// The first phone number of a visiting card, and whom it is of.
pub fn card(vcard: &str) -> (String, String) {
    let (mut name, mut number) = (String::new(), String::new());
    for line in vcard.lines().map(|l| l.trim_end_matches('\r')) {
        let Some((key, value)) = line.split_once(':') else { continue };
        let key = key.rsplit('.').next().unwrap_or(key).to_ascii_uppercase();
        if key == "FN" && name.is_empty() { name = value.trim().replace("\\,", ","); }
        if (key == "TEL" || key.starts_with("TEL;")) && number.is_empty() {
            number = key.split(';').find_map(|p| p.strip_prefix("WAID=")).map(|d| format!("+{d}"))
                .unwrap_or_else(|| value.chars().filter(|c| c.is_ascii_digit() || *c == '+').collect());
        }
    }
    (name, number)
}

/// Kind, words and the rest. None for what isn't for people.
pub fn read(whole: &wa::Message) -> Option<New> {
    let m = whole.get_base_message();
    let mut n = New::default();
    let mut keep = true; // the message itself, to load its file, pass it on or vote
    if let Some(text) = whole.text_content() {
        n.text = text.into();
        keep = false;
    } else if let Some(p) = m.image_message.as_option() {
        n.kind = Kind::Photo;
        n.text = string(&p.caption);
        n.bytes = p.file_length.unwrap_or(0) as i64;
        n.size = fit(p.width.unwrap_or(0).into(), p.height.unwrap_or(0).into());
    } else if let Some(v) = m.video_message.as_option().or(m.ptv_message.as_option()) {
        n.kind = Kind::Video;
        n.text = string(&v.caption);
        n.bytes = v.file_length.unwrap_or(0) as i64;
        n.seconds = v.seconds.unwrap_or(0).into();
        n.size = fit(v.width.unwrap_or(0).into(), v.height.unwrap_or(0).into());
    } else if let Some(a) = m.audio_message.as_option() {
        n.kind = if a.ptt == Some(true) { Kind::Voice } else { Kind::Sound };
        n.bytes = a.file_length.unwrap_or(0) as i64;
        n.seconds = a.seconds.unwrap_or(0).into();
    } else if let Some(d) = m.document_message.as_option() {
        n.kind = Kind::File;
        n.name = [&d.file_name, &d.title].into_iter().map(string).find(|s| !s.is_empty()).unwrap_or_default();
        n.text = string(&d.caption);
        n.bytes = d.file_length.unwrap_or(0) as i64;
    } else if let Some(s) = m.sticker_message.as_option() {
        // A drawing in motion of a kind that this phone has nothing for
        n.kind = if s.is_lottie == Some(true) { Kind::Unknown } else { Kind::Sticker };
        n.bytes = s.file_length.unwrap_or(0) as i64;
        n.size = fit(s.width.filter(|w| *w > 0).unwrap_or(512).into(), s.height.filter(|h| *h > 0).unwrap_or(512).into());
        // They are drawn smaller than photos.
        n.size = (n.size.0 * 3 / 4, n.size.1 * 3 / 4);
    } else if let Some(l) = m.location_message.as_option() {
        n.kind = Kind::Place;
        n.text = [&l.name, &l.address].into_iter().map(string).filter(|s| !s.is_empty()).collect::<Vec<_>>().join("\n");
        n.place = (l.degrees_latitude.unwrap_or(0.0), l.degrees_longitude.unwrap_or(0.0));
    } else if let Some(l) = m.live_location_message.as_option() {
        n.kind = Kind::Place;
        n.text = string(&l.caption);
        n.place = (l.degrees_latitude.unwrap_or(0.0), l.degrees_longitude.unwrap_or(0.0));
    } else if let Some(c) = m.contact_message.as_option() {
        n.kind = Kind::Person;
        let (name, number) = card(c.vcard.as_deref().unwrap_or(""));
        n.text = if name.is_empty() { string(&c.display_name) } else { name };
        n.name = number;
    } else if let Some(c) = m.contacts_array_message.as_option() {
        n.kind = Kind::Person;
        let cards: Vec<_> = c.contacts.iter().map(|c| card(c.vcard.as_deref().unwrap_or(""))).collect();
        n.text = cards.iter().map(|c| c.0.as_str()).collect::<Vec<_>>().join(", ");
        n.name = cards.into_iter().map(|c| c.1).find(|n| !n.is_empty()).unwrap_or_default();
    } else if let Some(p) = poll(m) {
        n.kind = Kind::Poll;
        n.text = string(&p.name);
        n.many = p.selectable_options_count != Some(1);
        n.options = p.options.iter().take(12).map(|o| {
            let name = o.option_name.clone().unwrap_or_default();
            let hash = wacore::poll::compute_option_hash(&name).to_vec();
            (name, hash)
        }).collect();
    } else if let Some(c) = m.call_log_messsage.as_option() {
        n.kind = Kind::Call;
        n.seconds = c.duration_secs.unwrap_or(0);
        keep = false;
    } else if let Some(text) = business(m) {
        n.text = text;
        keep = false;
    } else if something(m) {
        n.kind = Kind::Unknown;
        keep = false;
    } else {
        return None;
    }
    if whole.is_view_once() && !matches!(n.kind, Kind::Words) {
        // It's for one look on the other phone, so its file isn't loaded here.
        n = New { kind: Kind::Once, ..New::default() };
        keep = false;
    }
    n.text = place(&n.text);
    n.forwarded = whole.is_forwarded();
    if let Some(context) = m.context_info() && let Some(id) = context.stanza_id.as_ref().filter(|i| !i.is_empty()) {
        let quoted = context.quoted_message.as_option().and_then(read).unwrap_or_default();
        n.quote = Some(Quote {
            id: id.clone(), sender: string(&context.participant), kind: quoted.kind,
            text: if quoted.kind == Kind::File { quoted.name } else { quoted.text.chars().take(200).collect() },
        });
    }
    if keep {
        let mut m = m.clone();
        // Its little picture stays: it's all there is until somebody loads the file.
        if let Some(c) = m.image_message.as_option_mut() { c.context_info.take(); }
        if let Some(c) = m.video_message.as_option_mut() { c.context_info.take(); }
        if let Some(c) = m.audio_message.as_option_mut() { c.context_info.take(); }
        if let Some(c) = m.document_message.as_option_mut() { c.context_info.take(); }
        if let Some(c) = m.sticker_message.as_option_mut() { c.context_info.take(); }
        if n.kind == Kind::Poll && !m.message_context_info.is_set() { m.message_context_info = whole.message_context_info.clone(); }
        n.proto = codec::message_to_vec(&m);
    }
    Some(n)
}

/// A kind that isn't known here, but that isn't housekeeping either.
fn something(m: &wa::Message) -> bool {
    if m.pin_in_chat_message.is_set() || m.keep_in_chat_message.is_set() || m.enc_reaction_message.is_set() || m.enc_comment_message.is_set()
        || m.secret_encrypted_message.is_set() || m.protocol_message.is_set() || m.album_message.is_set() || m.enc_event_response_message.is_set()
        || m.reaction_message.is_set() || m.poll_update_message.is_set() || m.placeholder_message.is_set() {
        return false;
    }
    if m.product_message.is_set() || m.order_message.is_set() || m.sticker_pack_message.is_set() || m.send_payment_message.is_set()
        || m.request_payment_message.is_set() || m.payment_invite_message.is_set() || m.call.is_set() { return true; }
    let mut rest = m.clone();
    rest.sender_key_distribution_message.take();
    rest.fast_ratchet_key_sender_key_distribution_message.take();
    rest.message_context_info.take();
    codec::message_encoded_len(&rest) > 0
}

pub fn what(whole: &wa::Message) -> What {
    let m = whole.get_base_message();
    if let Some(p) = m.protocol_message.as_option() {
        let id = || p.key.id.clone().filter(|i| !i.is_empty());
        return match p.r#type {
            Some(Type::REVOKE) if id().is_some() => What::TakeBack(Box::new((*p.key).clone())),
            Some(Type::MESSAGE_EDIT) => match (id(), p.edited_message.as_option()) {
                (Some(id), Some(new)) => match new.text_content().or(new.get_caption()) {
                    Some(text) => What::Edit { id, text: place(text) },
                    None => What::Nothing,
                },
                _ => What::Nothing,
            },
            Some(Type::EPHEMERAL_SETTING) => What::Vanish(p.ephemeral_expiration.unwrap_or(0).into()),
            _ => What::Nothing,
        };
    }
    if let Some(r) = m.reaction_message.as_option() {
        return if r.key.id.is_some() { What::React { to: Box::new((*r.key).clone()), emoji: string(&r.text) } } else { What::Nothing };
    }
    if let Some(p) = m.poll_update_message.as_option() {
        return if p.vote.is_set() { What::Vote(Box::new(p.clone())) } else { What::Nothing };
    }
    match read(whole) { Some(n) => What::New(Box::new(n)), None => What::Nothing }
}

/// Lines about a group. The screens put them in words, in the phone's language.
/// The first line says what happened and the others to whom.
pub mod news {
    pub const MADE: &str = "made";
    pub const ADDED: &str = "added";
    pub const JOINED: &str = "joined";
    pub const REMOVED: &str = "removed";
    pub const LEFT: &str = "left";
    pub const NAMED: &str = "named";
    pub const ABOUT: &str = "about";
    pub const CLOSED: &str = "closed";
    pub const OPENED: &str = "opened";
    pub const VANISH: &str = "vanish";
}

/// The same lines, as they come with the history.
pub fn stub(w: &wa::WebMessageInfo) -> Option<New> {
    use wa::web_message_info::StubType as S;
    let list = &w.message_stub_parameters;
    let first = || list.first().cloned().unwrap_or_default();
    // Since 2025 people are written as {"id":"…@lid","phoneNumber":"…"}.
    let who = || list.iter().map(|p| {
        if !p.starts_with('{') { return p.clone(); }
        ["\"phoneNumber\":\"", "\"id\":\""].iter().find_map(|k| p.split_once(k)).and_then(|(_, rest)| rest.split_once('"')).map(|(j, _)| j.to_string()).unwrap_or_default()
    }).filter(|p| !p.is_empty()).collect::<Vec<_>>().join("\n");
    let text = match w.message_stub_type? {
        S::GROUP_CREATE => news::MADE.into(),
        S::GROUP_CHANGE_SUBJECT => format!("{}\n{}", news::NAMED, first()),
        S::GROUP_CHANGE_DESCRIPTION => news::ABOUT.into(),
        S::GROUP_CHANGE_ANNOUNCE => if first() == "on" { news::CLOSED } else { news::OPENED }.into(),
        S::GROUP_PARTICIPANT_ADD => format!("{}\n{}", news::ADDED, who()),
        S::GROUP_PARTICIPANT_INVITE => format!("{}\n{}", news::JOINED, who()),
        S::GROUP_PARTICIPANT_REMOVE => format!("{}\n{}", news::REMOVED, who()),
        S::GROUP_PARTICIPANT_LEAVE => format!("{}\n{}", news::LEFT, who()),
        S::CHANGE_EPHEMERAL_SETTING => format!("{}\n{}", news::VANISH, first()),
        S::CALL_MISSED_VOICE | S::CALL_MISSED_VIDEO | S::CALL_MISSED_GROUP_VOICE | S::CALL_MISSED_GROUP_VIDEO =>
            return Some(New { kind: Kind::Call, ..New::default() }),
        S::REVOKE => return Some(New { kind: Kind::Deleted, ..New::default() }),
        _ => return None,
    };
    Some(New { kind: Kind::News, text, ..New::default() })
}

#[cfg(test)]
mod tests {
    use super::*;
    use waproto::protobuf::MessageField;

    fn words(text: &str) -> wa::Message { let mut m = wa::Message::default(); m.conversation = Some(text.into()); m }
    fn new(m: &wa::Message) -> New { match what(m) { What::New(n) => *n, other => panic!("{other:?}") } }

    #[test]
    fn plain_and_wrapped_words() {
        assert_eq!(new(&words("hello")).text, "hello");
        let mut outer = wa::Message::default();
        let mut inner = wa::message::FutureProofMessage::default();
        inner.message = MessageField::some(words("gone soon"));
        outer.ephemeral_message = MessageField::some(inner);
        let n = new(&outer);
        assert_eq!((n.kind, n.text.as_str(), n.proto.len()), (Kind::Words, "gone soon", 0));
    }

    #[test]
    fn an_answer_knows_what_it_answers() {
        let mut m = wa::Message::default();
        let mut e = wa::message::ExtendedTextMessage::default();
        e.text = Some("yes".into());
        let mut c = wa::ContextInfo::default();
        c.stanza_id = Some("Q1".into());
        c.participant = Some("447700900142@s.flipchat.net".into());
        let mut photo = wa::Message::default();
        let mut i = wa::message::ImageMessage::default();
        i.caption = Some("The sea".into());
        photo.image_message = MessageField::some(i);
        c.quoted_message = MessageField::some(photo);
        e.context_info = MessageField::some(c);
        m.extended_text_message = MessageField::some(e);
        let q = new(&m).quote.unwrap();
        assert_eq!((q.id.as_str(), q.kind, q.text.as_str()), ("Q1", Kind::Photo, "The sea"));
    }

    #[test]
    fn photos_keep_their_shape_and_once_ones_stay_away() {
        let mut m = wa::Message::default();
        let mut i = wa::message::ImageMessage::default();
        (i.width, i.height, i.file_length) = (Some(3000), Some(4000), Some(123));
        m.image_message = MessageField::some(i);
        let n = new(&m);
        assert_eq!((n.kind, n.size, n.bytes, n.proto.is_empty()), (Kind::Photo, (94, 126), 123, false));
        m.image_message.as_option_mut().unwrap().view_once = Some(true);
        let n = new(&m);
        assert_eq!((n.kind, n.size, n.proto.is_empty()), (Kind::Once, (0, 0), true));
        assert_eq!(fit(4000, 10), (168, 8));
        assert_eq!(fit(0, 10), (0, 0));
    }

    #[test]
    fn housekeeping_is_silent_and_the_unknown_is_not() {
        let mut m = wa::Message::default();
        assert!(matches!(what(&m), What::Nothing));
        m.sender_key_distribution_message = MessageField::some(Default::default());
        m.message_context_info = MessageField::some(Default::default());
        assert!(matches!(what(&m), What::Nothing));
        m.order_message = MessageField::some(Default::default());
        assert_eq!(new(&m).kind, Kind::Unknown);
    }

    #[test]
    fn taking_back_and_changing() {
        let mut p = wa::message::ProtocolMessage::default();
        let mut key = wa::MessageKey::default();
        key.id = Some("M1".into());
        p.key = MessageField::some(key);
        p.r#type = Some(Type::REVOKE);
        let mut m = wa::Message::default();
        m.protocol_message = MessageField::some(p);
        assert!(matches!(what(&m), What::TakeBack(k) if k.id.as_deref() == Some("M1")));
        let p = m.protocol_message.as_option_mut().unwrap();
        p.r#type = Some(Type::MESSAGE_EDIT);
        p.edited_message = MessageField::some(words("better"));
        assert!(matches!(what(&m), What::Edit { id, text } if id == "M1" && text == "better"));
    }

    #[test]
    fn cards() {
        let v = "BEGIN:VCARD\r\nVERSION:3.0\r\nN:Morgan;Alex;;;\r\nFN:Alex Morgan\r\nitem1.TEL;waid=447700900142:+44 7700 900142\r\nEND:VCARD";
        assert_eq!(card(v), ("Alex Morgan".into(), "+447700900142".into()));
        assert_eq!(card("FN:X\nTEL;type=CELL:07700 900-123").1, "07700900123");
        assert_eq!(card("nonsense"), (String::new(), String::new()));
    }

    #[test]
    fn very_long_words_are_cut_between_letters() {
        let long = "é".repeat(TEXT);
        assert!(place(&long).len() <= TEXT);
    }
}
