use super::*;
use crate::app::Note;

/// Telegram's side is played by the test: what it says goes in, and what it's asked comes out.
struct Play { t: Telegram, lines: mpsc::UnboundedReceiver<String>, notes: mpsc::UnboundedReceiver<Note> }

/// So that the shapes can be held against the library's own list of them
fn shown(v: &Value) { if std::env::var_os("SHOW_TD").is_some() { println!("TD{v}"); } }

impl Play {
    fn new() -> Play {
        let (line, lines) = mpsc::unbounded_channel();
        let (note, notes) = mpsc::unbounded_channel();
        Play { t: Telegram::new("/nowhere".into(), Voice::new(Net::Telegram, 1, note), Td::new(line)), lines, notes }
    }
    /// One that has joined, with a person, a group, a large group and a channel
    fn joined() -> Play {
        let mut p = Play::new();
        p.hear(json!({"@type": "updateAuthorizationState", "authorization_state": {"@type": "authorizationStateReady"}}));
        p.answer("getMe", json!({"@type": "user", "id": 1, "first_name": "Sam", "last_name": "", "phone_number": "447700900100", "type": {"@type": "userTypeRegular"}}));
        p.hear(json!({"@type": "updateUser", "user": {"@type": "user", "id": 7, "first_name": "Alex", "last_name": "Morgan", "phone_number": "447700900142", "type": {"@type": "userTypeRegular"}}}));
        p.hear(json!({"@type": "updateUser", "user": {"@type": "user", "id": 8, "first_name": "Helper", "last_name": "", "type": {"@type": "userTypeBot"}}}));
        p.hear(json!({"@type": "updateBasicGroup", "basic_group": {"@type": "basicGroup", "id": 20, "member_count": 3, "is_active": true, "status": {"@type": "chatMemberStatusMember"}}}));
        p.hear(json!({"@type": "updateSupergroup", "supergroup": {"@type": "supergroup", "id": 30, "member_count": 900, "is_channel": false, "status": {"@type": "chatMemberStatusAdministrator", "rights": {"@type": "chatAdministratorRights", "can_invite_users": true}}}}));
        p.hear(json!({"@type": "updateSupergroup", "supergroup": {"@type": "supergroup", "id": 40, "member_count": 90000, "is_channel": true, "status": {"@type": "chatMemberStatusMember"}}}));
        p.hear(chat(7, json!({"@type": "chatTypePrivate", "user_id": 7}), "Alex Morgan", 100));
        p.hear(chat(-20, json!({"@type": "chatTypeBasicGroup", "basic_group_id": 20}), "Five-a-side", 90));
        p.hear(chat(-1000000000030, json!({"@type": "chatTypeSupergroup", "supergroup_id": 30, "is_channel": false}), "Village", 80));
        p.hear(chat(-1000000000040, json!({"@type": "chatTypeSupergroup", "supergroup_id": 40, "is_channel": true}), "News", 70));
        p
    }
    fn hear(&mut self, v: Value) -> bool { shown(&v); self.t.heard(v) }
    fn lines(&mut self) -> Vec<Value> { std::iter::from_fn(|| self.lines.try_recv().ok()).map(|l| { let v: Value = serde_json::from_str(&l).unwrap(); shown(&v); v }).collect() }
    fn said(&mut self) -> Vec<Said> { std::iter::from_fn(|| match self.notes.try_recv() { Ok(Note::Said(_, _, s)) => Some(s), _ => None }).collect() }
    /// Answers the last question of a kind.
    fn answer(&mut self, to: &str, mut with: Value) {
        let asked = self.lines();
        let q = asked.iter().rfind(|q| kind(q) == to).unwrap_or_else(|| panic!("not asked {to}: {asked:?}"));
        with["@extra"] = q["@extra"].clone();
        self.hear(with);
    }
    fn refuse(&mut self, to: &str, code: i64, message: &str) { self.answer(to, json!({"@type": "error", "code": code, "message": message})); }
    /// The line that follows when it's told to do something
    async fn does(&mut self, job: Job) -> Value {
        self.lines();
        self.t.job(5, job);
        tokio::task::yield_now().await;
        let mut all = self.lines();
        assert_eq!(all.len(), 1);
        let mut line = all.remove(0);
        line.as_object_mut().unwrap().remove("@extra");
        line
    }
}

fn chat(id: i64, sort: Value, title: &str, order: i64) -> Value {
    json!({"@type": "updateNewChat", "chat": {"@type": "chat", "id": id, "type": sort, "title": title, "permissions": {"@type": "chatPermissions", "can_send_basic_messages": true, "can_change_info": true, "can_invite_users": false},
        "positions": [{"@type": "chatPosition", "list": {"@type": "chatListMain"}, "order": order.to_string(), "is_pinned": false}], "unread_count": 0, "last_read_outbox_message_id": 1000,
        "notification_settings": {"@type": "chatNotificationSettings", "use_default_mute_for": true, "mute_for": 0}}})
}
fn from(user: i64) -> Value { json!({"@type": "messageSenderUser", "user_id": user}) }
fn message(chat: i64, id: i64, user: i64, content: Value) -> Value {
    json!({"@type": "message", "id": id, "chat_id": chat, "sender_id": from(user), "is_outgoing": user == 1, "date": 1_800_000_000 + id, "content": content})
}
fn text(t: &str) -> Value { json!({"@type": "messageText", "text": {"@type": "formattedText", "text": t}}) }
fn stored(id: i64, size: i64) -> Value { json!({"@type": "file", "id": id, "size": size, "expected_size": size}) }
fn facts(all: &[Said], chat: &str) -> Option<Facts> { all.iter().rev().find_map(|s| match s { Said::Chat(f) if f.key == chat => Some((**f).clone()), _ => None }) }
fn pages(all: Vec<Said>) -> Vec<(Vec<New>, bool, i64, bool)> { all.into_iter().filter_map(|s| match s { Said::Page { list, newest, before, start, .. } => Some((list, newest, before, start)), _ => None }).collect() }
fn steps(all: Vec<Said>) -> Vec<Joining> { all.into_iter().filter_map(|s| match s { Said::Joining(j) => Some(j), _ => None }).collect() }

#[test]
fn joins_with_a_code_and_a_password() {
    let mut p = Play::new();
    let state = |v: Value| json!({"@type": "updateAuthorizationState", "authorization_state": v});
    p.hear(state(json!({"@type": "authorizationStateWaitPhoneNumber"})));
    assert!(p.lines().is_empty() && p.said().is_empty()); // Nobody wants to join yet.
    p.t.asked(Ask::Join("+447700900100".into()));
    let asked = p.lines();
    assert_eq!((kind(&asked[0]), words(&asked[0]["phone_number"])), ("setAuthenticationPhoneNumber", "+447700900100"));

    p.hear(state(json!({"@type": "authorizationStateWaitCode", "code_info": {"@type": "authenticationCodeInfo", "phone_number": "447700900100", "timeout": 60,
        "type": {"@type": "authenticationCodeTypeTelegramMessage", "length": 5}, "next_type": {"@type": "authenticationCodeTypeSms", "length": 5}}})));
    assert_eq!(steps(p.said()), [Joining { step: Step::Code, way: Way::App, other: Way::Text, digits: 5, wait: 60, ..Joining::default() }]);
    p.t.asked(Ask::OtherWay);
    assert_eq!(kind(&p.lines()[0]), "resendAuthenticationCode");
    p.t.asked(Ask::Answer(Step::Code, "12 345".into()));
    p.refuse("checkAuthenticationCode", 400, "PHONE_CODE_INVALID");
    assert!(matches!(&steps(p.said())[..], [j] if j.trouble == Trouble::Wrong && j.step == Step::Code && j.digits == 5));
    p.t.asked(Ask::Answer(Step::Code, "12-346".into()));
    assert_eq!(p.lines()[0]["code"], "12346");

    p.hear(state(json!({"@type": "authorizationStateWaitPassword", "password_hint": "the dog"})));
    assert_eq!(steps(p.said()), [Joining { step: Step::Password, hint: "the dog".into(), ..Joining::default() }]);
    p.t.asked(Ask::Answer(Step::Password, "a b".into()));
    p.refuse("checkAuthenticationPassword", 429, "Too Many Requests: retry after 40");
    assert_eq!(steps(p.said())[0].trouble, Trouble::TooOften);

    p.hear(state(json!({"@type": "authorizationStateReady"})));
    p.answer("getMe", json!({"@type": "user", "id": 1, "first_name": "Sam", "last_name": "Hill", "phone_number": "447700900100"}));
    let all = p.said();
    assert!(all.iter().any(|s| matches!(s, Said::In { key, name, number } if key == "t:1" && name == "Sam Hill" && number == "+447700900100")));
    assert!(all.iter().any(|s| matches!(s, Said::Loading(0))));
    // The chats come in turns, first the list and then the archive.
    p.answer("loadChats", json!({"@type": "ok"}));
    p.refuse("loadChats", 404, "Not Found");
    let asked = p.lines();
    assert_eq!(asked[0]["chat_list"]["@type"], "chatListArchive");
    p.t.answered(Later::Chats { archive: true, turn: 0 }, Err(Fault { code: 404, message: String::new() }));
    assert!(matches!(p.said().last(), Some(Said::Loading(-1))));
}

#[test]
fn says_why_it_cannot_join() {
    for (code, message, trouble) in [(400, "PHONE_NUMBER_BANNED", Trouble::Banned), (429, "Too Many Requests: retry after 9000", Trouble::TooOften), (400, "PHONE_NUMBER_INVALID", Trouble::Wrong),
                                     (406, "UPDATE_APP_TO_LOGIN", Trouble::Outdated), (500, "Request aborted", Trouble::NoNetwork)] {
        let mut p = Play::new();
        p.t.asked(Ask::Join("+447700900100".into()));
        p.hear(json!({"@type": "updateAuthorizationState", "authorization_state": {"@type": "authorizationStateWaitPhoneNumber"}}));
        p.refuse("setAuthenticationPhoneNumber", code, message);
        assert!(matches!(&p.said()[..], [Said::Out(t)] if *t == trouble), "{message}");
    }
    // Where Telegram sends the code to a place that this phone can't look at, it says so.
    let mut p = Play::new();
    p.hear(json!({"@type": "updateAuthorizationState", "authorization_state": {"@type": "authorizationStateWaitCode", "code_info": {"@type": "authenticationCodeInfo", "timeout": 0,
        "type": {"@type": "authenticationCodeTypeFragment", "url": "x", "length": 5}, "next_type": null}}}));
    assert_eq!(steps(p.said())[0].trouble, Trouble::NoCode);
}

#[test]
fn a_session_that_ended_elsewhere_is_told() {
    let mut p = Play::joined();
    p.said();
    assert!(!p.hear(json!({"@type": "updateAuthorizationState", "authorization_state": {"@type": "authorizationStateClosed"}})));
    assert!(matches!(&p.said()[..], [Said::Out(Trouble::Ended)]) && p.t.leaving);
}

#[test]
fn chats_say_what_they_are_and_only_what_changed() {
    let mut p = Play::joined();
    let all = p.said();
    let f = facts(&all, "t:7").unwrap();
    assert_eq!((f.group, f.listed, f.name.as_deref(), f.callable, f.closed, f.archived), (false, true, Some("Alex Morgan"), Some(true), Some(false), Some(false)));
    let f = facts(&all, "t:-20").unwrap();
    assert_eq!((f.group, f.closed, f.admin, f.may_add, f.may_name, f.count), (true, Some(false), Some(false), Some(false), Some(true), Some(3)));
    let f = facts(&all, "t:-1000000000030").unwrap();
    assert_eq!((f.closed, f.admin, f.may_add, f.count), (Some(false), Some(true), Some(true), Some(900)));
    assert_eq!(facts(&all, "t:-1000000000040").unwrap().closed, Some(true)); // Only to read

    p.hear(json!({"@type": "updateChatTitle", "chat_id": 7, "title": "Alex Morgan"}));
    assert!(p.said().is_empty());
    p.hear(json!({"@type": "updateChatReadInbox", "chat_id": 7, "last_read_inbox_message_id": 1, "unread_count": 4}));
    assert_eq!(facts(&p.said(), "t:7").unwrap().unread, Some(4));
    p.hear(json!({"@type": "updateChatReadInbox", "chat_id": 7, "last_read_inbox_message_id": 5, "unread_count": 0}));
    p.hear(json!({"@type": "updateChatIsMarkedAsUnread", "chat_id": 7, "is_marked_as_unread": true}));
    assert_eq!(facts(&p.said(), "t:7").unwrap().unread, Some(-1));
    // All groups at once, but not a person
    p.hear(json!({"@type": "updateScopeNotificationSettings", "scope": {"@type": "notificationSettingsScopeGroupChats"}, "notification_settings": {"@type": "scopeNotificationSettings", "mute_for": i32::MAX}}));
    let all = p.said();
    assert_eq!((facts(&all, "t:-20").unwrap().muted, facts(&all, "t:7")), (Some(-1), None));
    // Into the archive, where its place in the list is empty
    for (which, order) in [("chatListArchive", "55"), ("chatListMain", "0")] {
        p.hear(json!({"@type": "updateChatPosition", "chat_id": 7, "position": {"@type": "chatPosition", "list": {"@type": which}, "order": order, "is_pinned": false}}));
    }
    assert_eq!(facts(&p.said(), "t:7").unwrap().archived, Some(true));
    p.hear(json!({"@type": "updateChatPosition", "chat_id": 7, "position": {"@type": "chatPosition", "list": {"@type": "chatListArchive"}, "order": "0", "is_pinned": false}}));
    assert!(p.said().iter().any(|s| matches!(s, Said::Gone(k) if k == "t:7")));
    p.hear(json!({"@type": "updateBasicGroup", "basic_group": {"@type": "basicGroup", "id": 20, "member_count": 2, "is_active": true, "status": {"@type": "chatMemberStatusLeft"}}}));
    assert_eq!(facts(&p.said(), "t:-20").unwrap().closed, Some(true));
}

#[test]
fn messages_become_what_the_screens_show() {
    let p = Play::joined();
    let get = |user: i64, content: Value| { let m = message(7, 2000, user, content); shown(&m); p.t.message(&m).unwrap() };
    let n = get(7, text("Hello\n"));
    assert_eq!((n.wid.as_str(), n.order, n.at, n.sender.as_str(), n.kind, n.state, n.text.as_str()), ("2000", 2000, 1_800_002_000, "t:7", Kind::Words, State::Received, "Hello"));
    let n = get(1, text("Hi"));
    assert_eq!((n.sender.as_str(), n.state), ("", State::Sent)); // Read only as far as 1000
    assert_eq!(p.t.message(&message(7, 900, 1, text("Hi"))).unwrap().state, State::Read);

    let side = |t: &str, id: i64, w: i64, h: i64| json!({"@type": "photoSize", "type": t, "photo": stored(id, w * h / 8), "width": w, "height": h});
    let photo = json!({"@type": "messagePhoto", "caption": plain("Look"), "is_secret": false, "photo": {"@type": "photo", "minithumbnail": {"@type": "minithumbnail", "width": 40, "height": 30, "data": "AAEC"},
        "sizes": [side("s", 1, 90, 67), side("m", 2, 320, 240), side("x", 3, 800, 600), side("y", 4, 1280, 960), side("w", 5, 2560, 1920)]}});
    let n = get(7, photo.clone());
    assert_eq!((n.kind, n.text.as_str(), n.size, n.preview.as_slice(), n.small, n.once, n.bytes), (Kind::Photo, "Look", (168, 126), &[0u8, 1, 2][..], true, false, 1280 * 960 / 8));
    assert_eq!((int(&file(&photo, true).unwrap()["id"]), int(&file(&photo, false).unwrap()["id"])), (2, 4));
    // What is for one look shows nothing before that.
    let mut m = message(7, 2000, 7, photo);
    m["self_destruct_type"] = json!({"@type": "messageSelfDestructTypeImmediately"});
    let n = p.t.message(&m).unwrap();
    assert!(n.once && !n.small && n.preview.is_empty());

    let film = |id: i64, w: i64, h: i64| json!({"@type": "alternativeVideo", "id": id.to_string(), "width": w, "height": h, "codec": "h264", "video": stored(id, 50)});
    let video = json!({"@type": "messageVideo", "caption": plain(""), "is_secret": false, "video": {"@type": "video", "duration": 12, "width": 1920, "height": 1080, "video": stored(9, 90_000_000),
        "thumbnail": {"@type": "thumbnail", "format": {"@type": "thumbnailFormatJpeg"}, "width": 320, "height": 180, "file": stored(8, 9000)}}, "alternative_videos": [film(10, 1280, 720), film(11, 426, 240), film(12, 256, 144)]});
    let n = get(7, video.clone());
    assert_eq!((n.kind, n.seconds, n.size, n.small, n.bytes, int(&file(&video, true).unwrap()["id"])), (Kind::Video, 12, (168, 94), true, 50, 8));
    let n = get(7, json!({"@type": "messageAnimation", "caption": plain(""), "is_secret": false, "animation": {"@type": "animation", "duration": 2, "width": 200, "height": 100, "animation": stored(13, 700)}}));
    assert_eq!((n.kind, n.bytes, n.small), (Kind::Gif, 700, false));
    // A drawing that moves has a still picture.
    let sticker = json!({"@type": "messageSticker", "is_premium": false, "sticker": {"@type": "sticker", "width": 512, "height": 512, "emoji": "🐈", "format": {"@type": "stickerFormatTgs"}, "sticker": stored(14, 5),
        "thumbnail": {"@type": "thumbnail", "format": {"@type": "thumbnailFormatWebp"}, "width": 128, "height": 128, "file": stored(15, 6)}}});
    assert_eq!((get(7, sticker.clone()).kind, int(&file(&sticker, false).unwrap()["id"])), (Kind::Sticker, 15));
    let n = get(7, json!({"@type": "messageVoiceNote", "caption": plain(""), "is_listened": true, "voice_note": {"@type": "voiceNote", "duration": 7, "mime_type": "audio/ogg", "voice": stored(16, 800)}}));
    assert_eq!((n.kind, n.seconds, n.heard, n.bytes), (Kind::Voice, 7, true, 800));
    let n = get(7, json!({"@type": "messageAudio", "caption": plain(""), "audio": {"@type": "audio", "duration": 200, "title": "Song", "performer": "Band", "file_name": "a.mp3", "audio": stored(17, 800)}}));
    assert_eq!((n.kind, n.name.as_str()), (Kind::Sound, "Band – Song"));
    let n = get(7, json!({"@type": "messageDocument", "caption": plain("The plan"), "document": {"@type": "document", "file_name": "plan.pdf", "document": stored(18, 900)}}));
    assert_eq!((n.kind, n.name.as_str(), n.text.as_str(), n.bytes), (Kind::File, "plan.pdf", "The plan", 900));
    let n = get(7, json!({"@type": "messageVenue", "venue": {"@type": "venue", "location": {"@type": "location", "latitude": 51.5, "longitude": -0.1}, "title": "Cafe", "address": "1 High Street"}}));
    assert_eq!((n.kind, n.place, n.text.as_str()), (Kind::Place, (51.5, -0.1), "Cafe\n1 High Street"));
    let n = get(7, json!({"@type": "messageLocation", "location": {"@type": "location", "latitude": 1.5, "longitude": 2.5}}));
    assert_eq!((n.kind, n.place), (Kind::Place, (1.5, 2.5)));
    let n = get(7, json!({"@type": "messageContact", "contact": {"@type": "contact", "phone_number": "447700900177", "first_name": "Kim", "last_name": "Lee"}}));
    assert_eq!((n.kind, n.text.as_str(), n.name.as_str()), (Kind::Person, "Kim Lee", "+447700900177"));
    let n = get(7, json!({"@type": "messagePoll", "poll": {"@type": "poll", "question": plain("When?"), "allows_multiple_answers": true,
        "options": [{"@type": "pollOption", "text": plain("Mon"), "voter_count": 2, "is_chosen": true}, {"@type": "pollOption", "text": plain("Tue"), "voter_count": 0, "is_chosen": false}]}}));
    assert_eq!((n.kind, n.text.as_str(), n.many, n.options), (Kind::Poll, "When?", true, vec![("Mon".into(), 2, true), ("Tue".into(), 0, false)]));
    let call = |why: &str, seconds: i64| json!({"@type": "messageCall", "is_video": true, "duration": seconds, "discard_reason": {"@type": why}});
    assert_eq!((get(7, call("callDiscardReasonMissed", 0)).seconds, get(7, call("callDiscardReasonHungUp", 65)).seconds), (0, 65));
    assert_eq!(get(7, json!({"@type": "messageUnsupported"})).kind, Kind::Unknown);

    let news = |user: i64, content: Value| { let m = message(-20, 2000, user, content); shown(&m); p.t.message(&m).unwrap().text };
    assert_eq!(news(7, json!({"@type": "messageChatAddMembers", "member_user_ids": [8, 1]})), "added\nt:8\nme");
    assert_eq!(news(7, json!({"@type": "messageChatAddMembers", "member_user_ids": [7]})), "joined\nt:7");
    assert_eq!(news(7, json!({"@type": "messageChatDeleteMember", "user_id": 7})), "left\nt:7");
    assert_eq!(news(1, json!({"@type": "messageChatDeleteMember", "user_id": 7})), "removed\nt:7");
    assert_eq!(news(7, json!({"@type": "messageChatChangeTitle", "title": "Six\na-side"})), "named\nSix a-side");
    assert_eq!(news(7, json!({"@type": "messageChatSetMessageAutoDeleteTime", "message_auto_delete_time": 86400})), "vanish\n86400");
    assert_eq!(news(7, json!({"@type": "messageChatBoost", "boost_count": 1})), "other");
    assert!(p.t.message(&message(7, 2000, 7, json!({"@type": "messageExpiredPhoto"}))).is_none());
}

#[test]
fn new_messages_come_once_and_bring_what_they_answer() {
    let mut p = Play::joined();
    (p.said(), p.lines());
    let mut m = message(7, 3000, 7, text("Yes"));
    m["reply_to"] = json!({"@type": "messageReplyToMessage", "chat_id": 7, "message_id": 2500});
    m["contains_unread_mention"] = true.into();
    p.hear(json!({"@type": "updateNewMessage", "message": m.clone()}));
    p.hear(json!({"@type": "updateChatLastMessage", "chat_id": 7, "last_message": m, "positions": [{"@type": "chatPosition", "list": {"@type": "chatListMain"}, "order": "200", "is_pinned": false}]}));
    let all = p.said();
    let mine: Vec<&Box<New>> = all.iter().filter_map(|s| match s { Said::Message { chat, new, old: false, .. } if chat == "t:7" => Some(new), _ => None }).collect();
    assert!(mine.len() == 1 && mine[0].mentions && mine[0].quote.as_ref().unwrap().wid == "2500");
    assert!(pages(all).is_empty()); // It's known already.
    p.answer("getRepliedMessage", message(7, 2500, 1, text("Coming?")));
    assert!(matches!(&p.said()[..], [Said::Quoted { chat, wid, quote }] if chat == "t:7" && wid == "3000" && quote.text == "Coming?" && quote.sender.is_empty() && quote.wid == "2500"));

    // Changes, by anybody
    p.hear(json!({"@type": "updateMessageEdited", "chat_id": 7, "message_id": 3000, "edit_date": 1_800_004_000}));
    let mut m = message(7, 3000, 7, text("Yes!"));
    m["edit_date"] = 1_800_004_000.into();
    p.answer("getMessageLocally", m);
    assert!(matches!(&p.said()[..], [Said::Changed { new, .. }] if new.edited && new.text == "Yes!"));
    p.hear(json!({"@type": "updateMessageInteractionInfo", "chat_id": 7, "message_id": 3000, "interaction_info": {"@type": "messageInteractionInfo", "reactions": {"@type": "messageReactions", "reactions": [
        {"@type": "messageReaction", "type": {"@type": "reactionTypeEmoji", "emoji": "👍"}, "total_count": 2, "is_chosen": true},
        {"@type": "messageReaction", "type": {"@type": "reactionTypeCustomEmoji", "custom_emoji_id": "5"}, "total_count": 1, "is_chosen": false}]}}}));
    assert!(matches!(&p.said()[..], [Said::Reactions { wid, list, .. }] if wid == "3000" && *list == [("👍".to_string(), 2, true), ("⭐".to_string(), 1, false)]));
    p.hear(json!({"@type": "updateDeleteMessages", "chat_id": 7, "message_ids": [3000], "is_permanent": true, "from_cache": false}));
    p.hear(json!({"@type": "updateDeleteMessages", "chat_id": 7, "message_ids": [2999], "is_permanent": false, "from_cache": true})); // Only forgotten by the library
    assert!(matches!(&p.said()[..], [Said::Erased { wids, .. }] if *wids == ["3000"]));
    p.hear(json!({"@type": "updateChatAction", "chat_id": 7, "sender_id": from(7), "action": {"@type": "chatActionTyping"}}));
    p.hear(json!({"@type": "updateChatAction", "chat_id": 7, "sender_id": from(7), "action": {"@type": "chatActionCancel"}}));
    assert!(matches!(&p.said()[..], [Said::Writes { on: true, .. }, Said::Writes { on: false, who, .. }] if who == "t:7"));
    p.hear(json!({"@type": "updateChatReadOutbox", "chat_id": 7, "last_read_outbox_message_id": 2600}));
    assert!(matches!(&p.said()[..], [Said::ReadUntil { order: 2600, .. }]));
}

#[test]
fn the_past_comes_in_pieces_without_gaps() {
    let mut p = Play::joined();
    (p.said(), p.lines());
    let few = |ids: &[i64]| json!({"@type": "messages", "total_count": 9, "messages": ids.iter().map(|i| message(7, *i, 7, text("x"))).collect::<Vec<_>>()});
    p.t.asked(Ask::Open("t:7".into()));
    p.answer("getChatHistory", few(&[50]));         // The library has only the last one and asks for more.
    let asked = p.lines();
    assert_eq!((int(&asked[0]["from_message_id"]), int(&asked[0]["limit"])), (50, PAGE as i64 - 1));
    p.t.answered(Later::Page { chat: 7, before: 50, left: PAGE - 1, newest: false, tries: 1 }, Ok(few(&[40, 30])));
    p.answer("getChatHistory", few(&[]));
    let all: Vec<_> = pages(p.said()).into_iter().map(|(l, newest, before, start)| (l.iter().map(|n| n.order).collect::<Vec<_>>(), newest, before, start)).collect();
    assert_eq!(all, [(vec![50], true, 0, false), (vec![40, 30], false, 50, false), (vec![], false, 30, true)]);
    assert!(p.lines().is_empty());
}

#[test]
fn what_goes_out_has_a_shape_for_each_kind() {
    let mut p = Play::joined();
    p.lines();
    let mut send = |o: Out| { p.t.asked(Ask::Send(Box::new(Out { chat: "t:7".into(), id: 3, wid: "!3".into(), ..o }))); p.lines().remove(0) };
    let q = send(Out { text: "Hi".into(), quote: Some(Quote { wid: "2500".into(), ..Quote::default() }), ..Out::default() });
    assert_eq!((kind(&q), int(&q["chat_id"]), int(&q["reply_to"]["message_id"]), words(&q["input_message_content"]["text"]["text"])), ("sendMessage", 7, 2500, "Hi"));
    let file = || PathBuf::from("/f/3");
    for (o, sort, path) in [
        (Out { kind: Kind::Photo, size: (1500, 1000), text: "Look".into(), ..Out::default() }, "inputMessagePhoto", "/photo/photo/path"),
        (Out { kind: Kind::Video, size: (320, 240), seconds: 4, ..Out::default() }, "inputMessageVideo", "/video/video/path"),
        (Out { kind: Kind::Gif, size: (320, 240), seconds: 4, ..Out::default() }, "inputMessageAnimation", "/animation/animation/path"),
        (Out { kind: Kind::Sticker, size: (512, 512), ..Out::default() }, "inputMessageSticker", "/sticker/sticker/path"),
        (Out { kind: Kind::Voice, seconds: 4, bars: vec![0, 50, 100], ..Out::default() }, "inputMessageVoiceNote", "/voice_note/voice_note/path"),
        (Out { kind: Kind::Sound, seconds: 4, name: "Song".into(), ..Out::default() }, "inputMessageAudio", "/audio/audio/path"),
        (Out { kind: Kind::File, name: "plan.pdf".into(), ..Out::default() }, "inputMessageDocument", "/document/document/path"),
    ] {
        let q = send(Out { file: file(), ..o });
        assert_eq!((kind(&q["input_message_content"]), q["input_message_content"].pointer(path)), (sort, Some(&json!("/f/3"))));
    }
    let film = std::env::temp_dir().join(format!("openflip-tg-first-{}", std::process::id()));
    let q = send(Out { kind: Kind::Video, file: film.clone(), preview: crate::picture::of_film(&[0xf800; 32 * 24], 32, 24), ..Out::default() });
    let t = &q["input_message_content"]["video"]["thumbnail"];
    assert_eq!((int(&t["width"]), int(&t["height"]), std::fs::remove_file(film.with_extension("jpg")).is_ok()), (32, 24, true));
    assert_eq!(words(&t["thumbnail"]["path"]), film.with_extension("jpg").to_str().unwrap());
    assert_eq!(send(Out { kind: Kind::Place, place: (51.5, -0.1), ..Out::default() })["input_message_content"]["location"]["latitude"], 51.5);
    let q = send(Out { kind: Kind::Person, text: "Kim Lee".into(), name: "+447700900177".into(), ..Out::default() });
    assert_eq!((&q["input_message_content"]["contact"]["last_name"], &q["input_message_content"]["contact"]["phone_number"]), (&json!("Lee"), &json!("+447700900177")));
    let q = send(Out { forwarded: Some(Ref { chat: "t:-20".into(), wid: "44".into(), ..Ref::default() }), ..Out::default() });
    assert_eq!((kind(&q), int(&q["from_chat_id"]), &q["message_ids"]), ("forwardMessages", -20, &json!([44])));

    // The library names it first, and later again.
    p.t.asked(Ask::Send(Box::new(Out { chat: "t:7".into(), id: 4, wid: "!4".into(), text: "a".into(), ..Out::default() })));
    p.said();
    let mut m = message(7, 9001, 1, text("a"));
    m["sending_state"] = json!({"@type": "messageSendingStatePending"});
    p.hear(json!({"@type": "updateNewMessage", "message": m.clone()}));
    assert!(p.said().is_empty());
    p.answer("sendMessage", m);
    assert!(matches!(&p.said()[..], [Said::Took { id: 4, wid }] if wid == "9001"));
    p.hear(json!({"@type": "updateMessageSendSucceeded", "message": message(7, 9100, 1, text("a")), "old_message_id": 9001}));
    assert!(matches!(&p.said()[..], [Said::Sent { was, wid, order: 9100, .. }] if was == "9001" && wid == "9100"));
    let mut m = message(7, 9101, 1, text("b"));
    m["sending_state"] = json!({"@type": "messageSendingStateFailed", "can_retry": false});
    p.hear(json!({"@type": "updateMessageSendFailed", "message": m, "old_message_id": 9099, "error": {"@type": "error", "code": 400, "message": "PEER_FLOOD"}}));
    assert!(matches!(&p.said()[..], [Said::NotSent { wid, again: false, .. }] if wid == "9099") && kind(&p.lines()[0]) == "deleteMessages");
    for (code, again) in [(429, true), (500, true), (400, false)] {
        p.t.asked(Ask::Send(Box::new(Out { chat: "t:7".into(), id: 5, wid: "!5".into(), ..Out::default() })));
        p.refuse("sendMessage", code, "no");
        assert!(matches!(&p.said()[..], [Said::NotSent { wid, again: a, .. }] if wid == "!5" && *a == again));
    }
    // After a new beginning
    p.t.asked(Ask::Check { chat: "t:7".into(), wid: "9200".into() });
    p.answer("getMessageLocally", message(7, 9200, 1, text("c")));
    assert!(matches!(&p.said()[..], [Said::Sent { was, .. }] if was == "9200"));
    p.t.asked(Ask::Check { chat: "t:7".into(), wid: "9201".into() });
    p.refuse("getMessageLocally", 404, "Not Found");
    assert!(matches!(&p.said()[..], [Said::NotSent { again: false, .. }]));
}

#[test]
fn voices_have_five_bits_for_a_bar() {
    let w = waves(&[100; 40]);
    assert_eq!((w.len(), w[0], w[61], w[62]), (63, 0xff, 0xff, 0x0f));
    assert!(waves(&[]).is_empty() && waves(&[0; 7]).iter().all(|b| *b == 0));
    // The second bar alone: five bits from the sixth on
    let mut bars = [0u8; 100];
    bars[1] = 100;
    assert_eq!(waves(&bars)[..2], [0xe0, 0x03]);
}

#[tokio::test]
async fn what_the_owner_does_is_told_and_answered() {
    let mut p = Play::joined();
    let target = || Ref { chat: "t:7".into(), wid: "2500".into(), sender: "t:7".into(), at: 1 };
    let is = |v: Value, sort: &str| { assert_eq!((kind(&v), int(&v["chat_id"]) != 0), (sort, true)); v };
    let v = is(p.does(Job::Read { chat: "t:7".into(), list: vec![("t:7".into(), "5".into()), ("t:7".into(), "6".into())], visible: true }).await, "viewMessages");
    assert_eq!((&v["message_ids"], &v["force_read"]), (&json!([5, 6]), &json!(true)));
    is(p.does(Job::Heard { target: target(), visible: true }).await, "openMessageContent");
    let v = is(p.does(Job::React { target: target(), emoji: "👍".into(), was: String::new() }).await, "addMessageReaction");
    assert_eq!(v["reaction_type"]["emoji"], "👍");
    let v = is(p.does(Job::React { target: target(), emoji: String::new(), was: "👍".into() }).await, "removeMessageReaction");
    assert_eq!(v["reaction_type"]["emoji"], "👍");
    assert_eq!(is(p.does(Job::TakeBack(target())).await, "deleteMessages")["revoke"], true);
    assert_eq!(is(p.does(Job::Hide(target())).await, "deleteMessages")["revoke"], false);
    is(p.does(Job::Edit { target: target(), text: "New".into(), kind: Kind::Words as i64, wid: String::new() }).await, "editMessageText");
    is(p.does(Job::Edit { target: target(), text: "New".into(), kind: Kind::Photo as i64, wid: String::new() }).await, "editMessageCaption");
    is(p.does(Job::Vote { target: target(), options: vec![1] }).await, "setPollAnswer");
    is(p.does(Job::Vanish { chat: "t:7".into(), seconds: 86400 }).await, "setChatMessageAutoDeleteTime");
    is(p.does(Job::Clear("t:7".into())).await, "deleteChatHistory");
    is(p.does(Job::Name { chat: "t:-20".into(), name: "Six".into() }).await, "setChatTitle");
    is(p.does(Job::Remove { chat: "t:-20".into(), who: "t:8".into() }).await, "setChatMemberStatus");
    for (what, sort) in [(Mark::Archive, "addChatToList"), (Mark::Pin, "toggleChatIsPinned"), (Mark::Unread, "toggleChatIsMarkedAsUnread")] {
        for on in [true, false] { is(p.does(Job::Mark { chat: "t:7".into(), what, on }).await, sort); }
    }
    let v = is(p.does(Job::Mark { chat: "t:7".into(), what: Mark::Mute, on: true }).await, "setChatNotificationSettings");
    assert_eq!((&v["notification_settings"]["use_default_mute_for"], int(&v["notification_settings"]["mute_for"])), (&json!(false), i32::MAX as i64));
    p.t.job(6, Job::Mark { chat: "t:7".into(), what: Mark::Block, on: true });
    tokio::task::yield_now().await;
    p.said();
    p.answer("setMessageSenderBlockList", json!({"@type": "ok"}));
    tokio::task::yield_now().await;
    assert!(matches!(&p.said()[..], [Said::Did(6, true)]));

    // Somebody is looked up before they're added, and what Telegram refuses isn't tried for ever.
    p.t.job(7, Job::Add { chat: "t:-20".into(), number: "+447700900142".into() });
    tokio::task::yield_now().await;
    p.answer("searchUserByPhoneNumber", json!({"@type": "user", "id": 7}));
    tokio::task::yield_now().await;
    let asked = p.lines();
    assert_eq!((kind(&asked[0]), int(&asked[0]["user_id"]), int(&asked[0]["chat_id"])), ("addChatMember", 7, -20));
    for (code, over) in [(429, false), (400, true)] {
        p.t.job(8, Job::Leave("t:-20".into()));
        tokio::task::yield_now().await;
        p.refuse("leaveChat", code, "NO");
        tokio::task::yield_now().await;
        assert!(matches!(&p.said()[..], [Said::Did(8, o)] if *o == over));
    }
    // Nobody empties a large group for all.
    p.t.job(9, Job::Clear("t:-1000000000030".into()));
    tokio::task::yield_now().await;
    assert!(p.lines().is_empty() && matches!(&p.said()[..], [Said::Did(9, true)]));
}

#[tokio::test]
async fn files_end_up_with_the_service() {
    use std::os::unix::fs::PermissionsExt;
    let dir = std::env::temp_dir().join(format!("talk-td-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let (theirs, ours) = (dir.join("theirs"), dir.join("ours"));
    std::fs::write(&theirs, b"voice").unwrap();
    std::fs::set_permissions(&theirs, std::fs::Permissions::from_mode(0o600)).unwrap();
    let mut p = Play::joined();
    let voice = || message(7, 2500, 7, json!({"@type": "messageVoiceNote", "voice_note": {"@type": "voiceNote", "duration": 7, "voice": stored(16, 5)}}));
    let ask = |most: u64| Ask::Fetch { id: 3, at: Ref { chat: "t:7".into(), wid: "2500".into(), ..Ref::default() }, source: vec![], small: false, to: ours.clone(), most };
    p.t.asked(ask(1000));
    tokio::task::yield_now().await;
    p.said();
    p.answer("getMessage", voice());
    tokio::task::yield_now().await;
    p.answer("downloadFile", json!({"@type": "file", "id": 16, "local": {"@type": "localFile", "path": theirs, "is_downloading_completed": true}}));
    tokio::task::yield_now().await;
    assert!(matches!(&p.said()[..], [Said::Loaded { id: 3, small: false, got: Got::All }]));
    assert_eq!((std::fs::read(&ours).unwrap().as_slice(), std::fs::metadata(&ours).unwrap().permissions().mode() & 0o777), (&b"voice"[..], 0o640));
    assert_eq!(kind(&p.lines()[0]), "deleteFile");
    // Too large, gone, and no answer
    for (answer, got) in [(voice(), Got::NoRoom), (json!({"@type": "error", "code": 404, "message": "Not Found"}), Got::Gone), (json!({"@type": "error", "code": 500, "message": "Request aborted"}), Got::NoAnswer)] {
        p.t.asked(ask(2));
        tokio::task::yield_now().await;
        p.answer("getMessage", answer);
        tokio::task::yield_now().await;
        assert!(matches!(&p.said()[..], [Said::Loaded { got: g, .. }] if *g == got));
    }
    std::fs::remove_dir_all(&dir).unwrap();
}

#[tokio::test]
async fn short_films_are_found() {
    let dir = std::env::temp_dir().join(format!("openflip-tg-films-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let mut p = Play::joined();
    p.hear(json!({"@type": "updateOption", "name": "animation_search_bot_username", "value": {"@type": "optionValueString", "value": "films"}}));
    p.said();
    p.t.asked(Ask::Films(4, "cat".into()));
    tokio::task::yield_now().await;
    p.answer("searchPublicChat", json!({"@type": "chat", "id": 90, "type": {"@type": "chatTypePrivate", "user_id": 90}}));
    tokio::task::yield_now().await;
    let film = |id: i64, format: &str, sort: &str| json!({"@type": "inlineQueryResultAnimation", "id": id.to_string(), "title": "", "animation": {"@type": "animation", "duration": 2, "width": 320, "height": 240,
        "mime_type": sort, "animation": stored(id, 9000), "thumbnail": {"@type": "thumbnail", "format": {"@type": format}, "width": 90, "height": 60, "file": stored(id + 1, 900)}}});
    p.answer("getInlineQueryResults", json!({"@type": "inlineQueryResults", "results": [film(30, "thumbnailFormatMpeg4", "video/mp4"), film(40, "thumbnailFormatJpeg", "video/mp4"), film(50, "thumbnailFormatJpeg", "image/gif"), {"@type": "inlineQueryResultArticle"}]}));
    tokio::task::yield_now().await;
    let found = |small, file| Film { size: (320, 240), seconds: 2, bytes: 9000, small, file };
    assert!(matches!(&p.said()[..], [Said::Films(4, Some(l))] if *l == [found(31, 30), found(40, 40)]));
    std::fs::write(dir.join("theirs"), b"film").unwrap();
    p.t.asked(Ask::Film { what: Want::Send(3), file: 30, to: dir.join("ours") });
    tokio::task::yield_now().await;
    p.answer("downloadFile", json!({"@type": "file", "id": 30, "local": {"@type": "localFile", "path": dir.join("theirs"), "is_downloading_completed": true}}));
    tokio::task::yield_now().await;
    assert!(matches!(&p.said()[..], [Said::FilmHere(Want::Send(3), true)]) && dir.join("ours").exists());
    p.lines();
    p.t.asked(Ask::Films(5, "".into()));
    tokio::task::yield_now().await;
    p.answer("searchPublicChat", json!({"@type": "error", "code": 400, "message": "USERNAME_NOT_OCCUPIED"}));
    tokio::task::yield_now().await;
    assert!(matches!(&p.said()[..], [Said::Films(5, None)]));
    std::fs::remove_dir_all(&dir).unwrap();
}

#[tokio::test]
async fn people_are_found_and_groups_made() {
    let mut p = Play::joined();
    p.t.asked(Ask::Find("+447700900142".into()));
    tokio::task::yield_now().await;
    p.said();
    p.answer("searchUserByPhoneNumber", json!({"@type": "user", "id": 7}));
    tokio::task::yield_now().await;
    p.answer("createPrivateChat", json!({"@type": "chat", "id": 7}));
    tokio::task::yield_now().await;
    assert!(matches!(&p.said()[..], [Said::Found(Ok(Some(k)))] if k == "t:7"));
    p.t.asked(Ask::Find("+447700900143".into()));
    tokio::task::yield_now().await;
    p.refuse("searchUserByPhoneNumber", 404, "Not Found");
    tokio::task::yield_now().await;
    assert!(matches!(&p.said()[..], [Said::Found(Ok(None))]));
    p.t.asked(Ask::Group { name: "Six".into(), numbers: vec!["+447700900142".into()] });
    tokio::task::yield_now().await;
    p.answer("searchUserByPhoneNumber", json!({"@type": "user", "id": 7}));
    tokio::task::yield_now().await;
    p.answer("createNewBasicGroupChat", json!({"@type": "createdBasicGroupChat", "chat_id": -21}));
    tokio::task::yield_now().await;
    assert!(matches!(&p.said()[..], [Said::Found(Ok(Some(k)))] if k == "t:-21"));

    p.t.asked(Ask::About("t:-1000000000030".into()));
    tokio::task::yield_now().await;
    p.answer("getSupergroupFullInfo", json!({"@type": "supergroupFullInfo", "description": "All of us", "member_count": 900, "can_get_members": true}));
    tokio::task::yield_now().await;
    let one = |user: i64, status: &str| json!({"@type": "chatMember", "member_id": from(user), "status": {"@type": status}});
    p.answer("getSupergroupMembers", json!({"@type": "chatMembers", "total_count": 900, "members": [one(1, "chatMemberStatusAdministrator"), one(7, "chatMemberStatusMember")]}));
    tokio::task::yield_now().await;
    let f = facts(&p.said(), "t:-1000000000030").unwrap();
    assert_eq!((f.about.as_deref(), f.members, f.count), (Some("All of us"), Some(vec![("".into(), true), ("t:7".into(), false)]), Some(900)));
}

/// With another program in the library's place
#[tokio::test]
async fn begins_and_ends_with_its_library() {
    use std::os::unix::fs::PermissionsExt;
    let dir = std::env::temp_dir().join(format!("talk-tdrun-{}", std::process::id()));
    std::fs::create_dir_all(dir.join("t")).unwrap();
    let program = dir.join("library");
    let state = |s: &str| format!("echo '{}'\n", json!({"@type": "updateAuthorizationState", "authorization_state": {"@type": s}}));
    std::fs::write(&program, format!("#!/bin/sh\n{}while read -r l; do case $l in *setTdlibParameters*) {};; *'\"close\"'*|*'\"destroy\"'*) {}exit;; esac; done\n",
        state("authorizationStateWaitTdlibParameters"), state("authorizationStateWaitPhoneNumber").trim_end(), state("authorizationStateClosed"))).unwrap();
    std::fs::set_permissions(&program, std::fs::Permissions::from_mode(0o700)).unwrap();
    for (ask, stays) in [(Ask::Quit, true), (Ask::Leave, false)] {
        let (note, mut notes) = mpsc::unbounded_channel();
        let (to, asked) = mpsc::unbounded_channel();
        to.send(ask).unwrap();
        let keys = Some(((1, "x".to_string()), true));
        tokio::time::timeout(Duration::from_secs(10), run(program.clone(), keys, dir.join("t"), Voice::new(Net::Telegram, 1, note), asked)).await.unwrap().unwrap();
        assert_eq!(dir.join("t").exists(), stays);
        assert!(!matches!(notes.try_recv(), Ok(Note::Said(_, _, Said::Out(_)))));
    }
    // A build without the numbers from Telegram says that it can't.
    let (note, mut notes) = mpsc::unbounded_channel();
    let (to, asked) = mpsc::unbounded_channel();
    (to.send(Ask::Join("+44".into())).unwrap(), to.send(Ask::Quit).unwrap());
    run(program, None, dir.join("t"), Voice::new(Net::Telegram, 1, note), asked).await.unwrap();
    assert!(matches!(notes.try_recv(), Ok(Note::Said(_, _, Said::Trouble(Trouble::NotBuilt)))) && matches!(notes.try_recv(), Ok(Note::Said(_, _, Said::Out(Trouble::NotBuilt)))));
    std::fs::remove_dir_all(&dir).unwrap();
}

#[test]
fn links_behind_words_are_written_out() {
    let link = |offset: i64, length: i64, url: &str| json!({"@type": "textEntity", "offset": offset, "length": length, "type": {"@type": "textEntityTypeTextUrl", "url": url}});
    let with = |t: &str, e: Vec<Value>| said(&json!({"@type": "formattedText", "text": t, "entities": e}));
    assert_eq!(with("😀 See here, and there", vec![link(17, 5, "https://b.example/2"), link(7, 4, "https://a.example/1")]), "😀 See here (https://a.example/1), and there (https://b.example/2)");
    assert_eq!(with("a.example", vec![link(0, 9, "https://a.example/")]), "a.example");
    // One that reaches too far
    assert_eq!(with("Look", vec![link(2, 400, "https://a.example")]), "Look (https://a.example)");
    assert_eq!(with("Look", vec![link(-9, -4, "https://a.example")]), " (https://a.example)Look");
}

#[test]
fn calls() {
    use crate::carry::{Agreed, Bytes, Over, Relay};
    fn called(p: &mut Play) -> Vec<Called> { p.said().into_iter().filter_map(|s| match s { Said::Call(c) => Some(c), _ => None }).collect() }
    let update = |id: i64, mine: bool, state: Value| json!({"@type": "updateCall", "call": {"@type": "call", "id": id, "unique_id": (id + 900).to_string(), "user_id": 7, "is_outgoing": mine, "is_video": true, "state": state}});
    let pending = |received: bool| json!({"@type": "callStatePending", "is_created": true, "is_received": received});
    let over = |why: &str| json!({"@type": "callStateDiscarded", "reason": {"@type": why}, "need_rating": false, "need_debug_information": false, "need_log": false});
    let mut p = Play::joined();
    p.said();

    // The owner calls. The library says its number for that in the news, before it answers.
    p.t.asked(Ask::Call(Calling::Ring { who: "t:7".into(), id: 1 << 40, video: true }));
    p.hear(update(3, true, pending(false)));
    assert!(called(&mut p).is_empty());
    p.hear(update(3, true, pending(true)));
    assert!(matches!(called(&mut p)[..], [Called::RingsThere(id)] if id == 1 << 40));
    p.answer("createCall", json!({"@type": "callId", "id": 3}));
    p.hear(update(3, true, json!({"@type": "callStateExchangingKeys"})));
    assert!(matches!(called(&mut p)[..], [Called::Joins(_)]));
    let key = vec![5u8; 256];
    let server = |id: i64, v6: &str, sort: Value| json!({"@type": "callServer", "id": id.to_string(), "ip_address": "192.0.2.1", "ipv6_address": v6, "port": 598, "type": sort});
    let own = |tag: &[u8], tcp: bool| json!({"@type": "callServerTypeTelegramReflector", "peer_tag": BASE64_STANDARD.encode(tag), "is_tcp": tcp});
    p.hear(update(3, true, json!({"@type": "callStateReady", "protocol": {"@type": "callProtocol", "udp_p2p": true, "udp_reflector": true, "min_layer": 65, "max_layer": 92, "library_versions": ["99.0.0", "10.0.0", "11.0.0"]},
        "servers": [server(20, "2001:db8::1", own(&[1, 171], false)), server(-4, "", own(&[2], true)),
                    server(9, "", json!({"@type": "callServerTypeWebrtc", "username": "u", "password": "p", "supports_turn": true, "supports_stun": true}))],
        "config": "{}", "encryption_key": BASE64_STANDARD.encode(&key), "emojis": ["a", "b", "c", "d"], "allow_p2p": true, "is_group_call_supported": false, "custom_parameters": "{\"x\":1}"})));
    let way = |id, host: &str, user: &str, password: &str, turn, tcp| Relay { id, host: host.into(), port: 598, user: user.into(), password: password.into(), turn, tcp };
    let Called::Begin(id, a) = called(&mut p).remove(0) else { panic!() };
    assert_eq!(id, 1 << 40);
    assert_eq!(*a, Agreed { outgoing: true, key: Bytes(key), version: "10.0.0".into(), more: "{\"x\":1}".into(), direct: true, connect: 30., quiet: 10., relays: vec![
        way(2, "192.0.2.1", "reflector", "01ab", true, false), way(2, "2001:db8::1", "reflector", "01ab", true, false), way(1, "192.0.2.1", "reflector", "02", true, true),
        way(0, "192.0.2.1", "", "", false, false), way(0, "192.0.2.1", "u", "p", true, false)] });
    p.hear(json!({"@type": "updateNewCallSignalingData", "call_id": 3, "data": BASE64_STANDARD.encode(b"hi")}));
    assert!(matches!(&called(&mut p)[..], [Called::Signal(_, d)] if d.0 == b"hi"));
    p.lines();
    p.t.asked(Ask::Call(Calling::Signal(1 << 40, Bytes(b"ho".to_vec()))));
    p.t.asked(Ask::Call(Calling::HangUp { id: 1 << 40, seconds: 12, lost: false, busy: false }));
    let asked = p.lines();
    assert_eq!((kind(&asked[0]), int(&asked[0]["call_id"]), words(&asked[0]["data"])), ("sendCallSignalingData", 3, "aG8="));
    assert_eq!((kind(&asked[1]), int(&asked[1]["call_id"]), int(&asked[1]["duration"])), ("discardCall", 3, 12));
    p.hear(update(3, true, json!({"@type": "callStateHangingUp"})));
    p.hear(update(3, true, over("callDiscardReasonHungUp")));
    assert!(matches!(called(&mut p)[..], [Called::Over(_, Over::HungUp)]) && p.t.talks.is_empty());

    // The owner thinks better of it before the library has a number for the call, and another one isn't wanted there.
    p.t.asked(Ask::Call(Calling::Ring { who: "t:7".into(), id: 50, video: false }));
    p.t.asked(Ask::Call(Calling::HangUp { id: 50, seconds: 0, lost: false, busy: false }));
    assert_eq!(p.lines().iter().map(kind).collect::<Vec<_>>(), ["createCall"]);
    p.hear(update(4, true, pending(false)));
    assert_eq!((kind(&p.lines()[0]), called(&mut p).len()), ("discardCall", 0));
    p.hear(update(4, true, over("callDiscardReasonMissed")));
    for (code, message, why) in [(403, "USER_PRIVACY_RESTRICTED", Over::NotAllowed), (4005000, "Call timeout expired", Over::Unanswered), (500, "INTERNAL", Over::Failed)] {
        p.t.asked(Ask::Call(Calling::Ring { who: "t:7".into(), id: 51, video: false }));
        p.hear(update(5, true, json!({"@type": "callStateError", "error": {"@type": "error", "code": code, "message": message}})));
        assert!(matches!(called(&mut p).last(), Some(Called::Over(51, w)) if *w == why), "{message}");
    }

    // Somebody calls, twice. The first is declined, and the second comes while the phone is busy.
    for (n, busy) in [(6, false), (7, true)] {
        p.hear(update(n, false, pending(false)));
        p.hear(update(n, false, pending(true)));
        assert!(matches!(&called(&mut p)[..], [Called::Rings { who, id, video: true }] if who == "t:7" && *id == n as u64));
        p.lines();
        p.t.asked(Ask::Call(Calling::HangUp { id: n as u64, seconds: 0, lost: false, busy }));
        assert_eq!(kind(&p.lines()[0]), "discardCall");
        p.hear(update(n, false, over("callDiscardReasonDeclined")));
        p.said();
        let told = message(7, 2000 + n, 7, json!({"@type": "messageCall", "unique_id": (n + 900).to_string(), "is_video": true, "discard_reason": {"@type": "callDiscardReasonDeclined"}, "duration": 0}));
        p.hear(json!({"@type": "updateNewMessage", "message": told}));
        assert!(p.said().iter().any(|s| matches!(s, Said::Message { old, new, .. } if *old != busy && new.kind == Kind::Call && new.seconds == 0)));
    }
    p.hear(update(8, false, pending(false)));
    p.lines();
    p.t.asked(Ask::Call(Calling::PickUp(8)));
    let asked = p.lines();
    assert_eq!((kind(&asked[0]), int(&asked[0]["call_id"]), &asked[0]["protocol"]["library_versions"][0]), ("acceptCall", 8, &json!("11.0.0")));
}
