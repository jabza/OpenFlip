// The whole service, but without WhatsApp. The test plays both ends: what comes
// from the web, and a shell on the socket.
use super::*;
use crate::shell::tests::Screen;
use std::io::Read;
use std::os::fd::{AsRawFd, OwnedFd};
use wacore::types::events::*;
use wacore::types::message::MessageInfo;
use waproto::protobuf::MessageField as Field;

const ME: &str = "447700900001@s.whatsapp.net";
const ADA: &str = "447700900123@s.whatsapp.net";
const ADA_HIDDEN: &str = "111222333@lid";
const GROUP: &str = "120363000000000001@g.us";

struct Phone { dir: PathBuf, notes: mpsc::UnboundedSender<Note>, past: mpsc::Sender<Past>, screen: Screen, service: Option<std::thread::JoinHandle<()>>, heard: Vec<String> }

fn jid(s: &str) -> Jid { s.parse().unwrap() }
fn when(s: i64) -> wacore::Timestamp { wacore::Timestamp::from_secs(s).unwrap() }
fn words(text: &str) -> wa::Message { let mut m = wa::Message::default(); m.conversation = Some(text.into()); m }

impl Phone {
    fn new(name: &str) -> Phone {
        let dir = std::env::temp_dir().join(format!("openflip-wa-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let (notes, noted) = mpsc::unbounded_channel();
        let (past, passed) = mpsc::channel(2);
        let (d, n, p) = (dir.clone(), notes.clone(), past.clone());
        let (ready, is_ready) = std::sync::mpsc::channel();
        let service = std::thread::spawn(move || {
            tokio::runtime::Builder::new_current_thread().enable_all().build().unwrap().block_on(async move {
                let app = App::new(&d, Shell::open(Some(&d.join("socket"))).unwrap(), n, p).unwrap();
                ready.send(()).unwrap();
                app.run(noted, passed).await;
            })
        });
        is_ready.recv().unwrap();
        let screen = Screen::open(&dir.join("socket"));
        let mut p = Phone { dir, notes, past, screen, service: Some(service), heard: vec![] };
        assert!(p.hear("status").starts_with("status\n1\n0\n0\n-1\n0\n"));
        p
    }
    fn event(&self, e: Event) { self.notes.send(Note::Event(Arc::new(e))).ok().unwrap(); }
    /// Everything up to the first that starts so
    fn hear_with(&mut self, start: &str) -> (String, Option<OwnedFd>) {
        let end = std::time::Instant::now() + Duration::from_secs(5);
        while std::time::Instant::now() < end {
            if let Some((w, f)) = self.screen.hear(100) {
                let hit = w.starts_with(start);
                self.heard.push(w.clone());
                if hit { return (w, f); }
            }
        }
        panic!("Nothing like {start:?}, only {:?}", &self.heard[self.heard.len().saturating_sub(12)..]);
    }
    /// What came up to now doesn't count.
    fn forget(&mut self) { while self.screen.hear(100).is_some() {} self.heard.clear(); }
    fn hear(&mut self, start: &str) -> String { self.hear_with(start).0 }
    fn linked(&mut self) {
        self.event(Event::PairingQrCode(PairingQrCode::builder().code("2@abc".into()).timeout(Duration::from_secs(60)).build()));
        assert_eq!(self.hear("status\n2").split('\n').nth(6), Some("2@abc"));
        self.event(Event::PairSuccess(PairSuccess::builder().id(jid(ME)).lid(jid("999@lid")).business_name("".into()).platform("android".into()).build()));
        assert_eq!(self.hear("status\n3").split('\n').nth(8), Some("+447700900001"));
        self.event(Event::Connected(Connected::builder().build()));
        self.hear("status\n3\n2");
    }
    fn message(&self, chat: &str, from: &str, id: &str, at: i64, m: wa::Message) {
        let mut i = MessageInfo::default();
        (i.source.chat, i.source.sender, i.source.is_group, i.source.is_from_me) = (jid(chat), jid(from), is_group(chat), from == ME);
        if from == ADA { i.source.sender_alt = Some(jid(ADA_HIDDEN)); }
        if from == ADA_HIDDEN { i.source.sender_alt = Some(jid(ADA)); }
        (i.id, i.push_name, i.timestamp) = (id.into(), "Ada".into(), when(at));
        let (done, wait) = oneshot::channel();
        self.notes.send(Note::Messages(vec![InboundMessage::builder().message(Arc::new(m)).info(Arc::new(i)).build()], Some(done))).ok().unwrap();
        // WhatsApp may forget it now, so it has to be there.
        assert!(wait.blocking_recv().unwrap());
    }
    fn ask<T: rusqlite::types::FromSql>(&self, sql: &str) -> T {
        let db = rusqlite::Connection::open_with_flags(self.dir.join("chats.db"), rusqlite::OpenFlags::SQLITE_OPEN_READ_ONLY).unwrap();
        db.busy_timeout(Duration::from_secs(2)).unwrap();
        db.query_row(sql, [], |r| r.get(0)).unwrap_or_else(|e| panic!("{sql}: {e}"))
    }
    fn change(&self, sql: &str) { let db = rusqlite::Connection::open(self.dir.join("chats.db")).unwrap(); db.busy_timeout(Duration::from_secs(2)).unwrap(); db.execute_batch(sql).unwrap(); }
    fn until(&self, sql: &str, value: i64) {
        for _ in 0..200 { if self.ask::<i64>(sql) == value { return; } std::thread::sleep(Duration::from_millis(10)); }
        panic!("{sql} stays {}", self.ask::<i64>(sql));
    }
}
impl Drop for Phone {
    fn drop(&mut self) {
        let _ = self.notes.send(Note::Quit);
        if let Some(s) = self.service.take() && s.join().is_err() && !std::thread::panicking() { panic!("The service fell over"); }
        let _ = std::fs::remove_dir_all(&self.dir);
    }
}

fn jpeg(w: u16, h: u16) -> Vec<u8> {
    let mut out = vec![];
    let rgb: Vec<u8> = (0..w as usize * h as usize).flat_map(|i| [(i % w as usize * 255 / w as usize) as u8, 90, 200]).collect();
    jpeg_encoder::Encoder::new(&mut out, 80).encode(&rgb, w, h, jpeg_encoder::ColorType::Rgb).unwrap();
    out
}

#[test]
fn words_come_and_go() {
    let mut p = Phone::new("words");
    p.linked();
    p.message(ADA, ADA, "A1", 1000, words("Hello"));
    assert_eq!(p.hear("event"), "event\n0\n1\n1");
    p.hear("changed");
    // From her hidden address, and once more, as after a power cut
    p.message(ADA_HIDDEN, ADA_HIDDEN, "A2", 1001, words("Are you there?"));
    p.message(ADA_HIDDEN, ADA_HIDDEN, "A2", 1001, words("Are you there?"));
    assert_eq!((p.ask::<i64>("SELECT count(*) FROM chat"), p.ask::<i64>("SELECT count(*) FROM message"), p.ask::<i64>("SELECT unread FROM chat")), (1, 2, 2));
    assert_eq!(p.ask::<String>("SELECT push FROM person WHERE number = '+447700900123'"), "Ada");

    p.screen.say("visible\n1\n1");
    p.screen.say("open\n1");
    p.until("SELECT unread FROM chat", 0);
    assert_eq!(p.ask::<String>("SELECT words FROM todo"), "read\n111222333@lid\n\n1\nA2,A1");
    // One that comes while the chat is in front is read at once, and makes no sound.
    p.forget();
    p.message(ADA, ADA, "A3", 1002, words("?"));
    p.until("SELECT count(*) FROM todo WHERE words LIKE '%A3'", 1);
    assert_eq!(p.ask::<i64>("SELECT unread FROM chat"), 0);

    p.screen.say("draft\n1\nYes, I");
    p.until("SELECT draft = 'Yes, I' FROM chat", 1);
    p.screen.say("send\n1\n2\nYes, I am.\nSorry!");
    p.until("SELECT count(*) FROM message WHERE state = 1 AND quote = 'A2' AND text = 'Yes, I am.' || char(10) || 'Sorry!'", 1);
    assert_eq!(p.ask::<String>("SELECT draft FROM chat"), "");
    // Her phone has it. And then she has read it.
    let wid = p.ask::<String>("SELECT wid FROM message WHERE sender = ''");
    for (kind, state) in [(ReceiptType::Delivered, 3), (ReceiptType::Read, 4), (ReceiptType::Delivered, 4)] {
        let source = MessageSource { chat: jid(ADA_HIDDEN), sender: jid(ADA_HIDDEN), ..Default::default() };
        p.event(Event::Receipt(Receipt::builder().source(source).message_ids(vec![wid.as_str().into()]).timestamp(when(1010)).r#type(kind).offline(false).build()));
        p.until("SELECT state FROM message WHERE sender = ''", state);
    }
    // She writes, and stops.
    let source = MessageSource { chat: jid(ADA), sender: jid(ADA), ..Default::default() };
    p.event(Event::ChatPresence(ChatPresenceUpdate::builder().source(source.clone()).state(ChatActivity::Typing).build()));
    assert_eq!(p.hear("typing"), format!("typing\n1\n{ADA}"));
    p.event(Event::ChatPresence(ChatPresenceUpdate::builder().source(source).state(ChatActivity::Idle).build()));
    assert_eq!(p.hear("typing"), "typing\n1\n");
    assert!(!p.heard.iter().any(|w| w.starts_with("event")));

    // Gone from the list on the other phone, so gone from here.
    p.event(Event::LoggedOut(Box::new(LoggedOut::builder().on_connect(false).reason(ConnectFailureReason::LoggedOut).build())));
    p.hear("status\n1\n0\n1\n");
    p.hear("event\n4");
    p.until("SELECT count(*) FROM message", 0);
    let file = std::fs::read(p.dir.join("chats.db")).unwrap();
    assert!(!file.windows(5).any(|w| w == b"Sorry") && !file.windows(12).any(|w| w == b"447700900123"));
}

#[test]
fn pictures_and_sounds() {
    let mut p = Phone::new("media");
    p.linked();
    p.screen.say("visible\n1\n0"); // Not on Wi-Fi, so nothing loads by itself
    let mut photo = wa::message::ImageMessage::default();
    (photo.width, photo.height, photo.caption, photo.jpeg_thumbnail, photo.mimetype) = (Some(1200), Some(1600), Some("The beach".into()), Some(jpeg(72, 96)), Some("image/jpeg".into()));
    let mut m = wa::Message::default();
    m.image_message = Field::some(photo);
    p.message(ADA, ADA, "P1", 1000, m);
    p.hear("event");
    p.screen.say("small\n1");
    assert_eq!(p.hear("small"), "small\n1");
    let (w, h): (i64, i64) = (p.ask("SELECT width FROM message"), p.ask("SELECT height FROM message"));
    assert_eq!((std::fs::metadata(p.dir.join("small/1")).unwrap().len() as i64, h), (w * h * 2, 126));

    // The large one: first the little picture, and the file when it's there.
    p.screen.say("show\n1\n240\n280\n1\n50\n50\n0");
    let (_, memory) = p.hear_with("screen");
    assert!(p.hear("shown").starts_with("shown\n240\n280\n"));
    std::fs::write(p.dir.join("files/1"), jpeg(1200, 1600)).unwrap();
    p.change("UPDATE message SET file = 2");
    p.screen.say("show\n1\n240\n280\n2\n0\n50\n0");
    p.screen.say("show\n0\n0\n0\n0\n0\n0\n0");
    p.screen.say("show\n1\n240\n280\n2\n0\n50\n0");
    let slot: usize = { p.heard.clear(); p.hear("shown").rsplit('\n').next().unwrap().parse().unwrap() };
    let map = unsafe { libc::mmap(std::ptr::null_mut(), crate::screen::BYTES, libc::PROT_READ, libc::MAP_SHARED, memory.unwrap().as_raw_fd(), 0) };
    let pixel = unsafe { *map.cast::<u16>().add(slot * crate::screen::PIXELS + 240 * 140 + 120) };
    assert_eq!(pixel >> 11 & 31, 9, "{pixel:04x}"); // 120 of 420 from the left, at twice the size

    // To the memory card
    p.screen.say("keep\n1");
    let (said, file) = p.hear_with("file");
    assert_eq!(said, "file\n1\nWhatsApp 1000 1.jpg");
    let mut copy = vec![];
    std::fs::File::from(file.unwrap()).read_to_end(&mut copy).unwrap();
    assert_eq!(copy.len(), jpeg(1200, 1600).len());

    // One from the memory card, to look at and then to send
    let card = p.dir.join("card.jpg");
    std::fs::write(&card, jpeg(3000, 2000)).unwrap();
    p.screen.give("pick", std::fs::File::open(&card).unwrap().as_raw_fd());
    assert_eq!(p.hear("picked"), "picked\n1");
    p.screen.say("show\n-1\n240\n280\n1\n50\n50\n0");
    p.hear("shown\n240\n280");
    p.screen.say("photo\n1\nLook");
    p.until("SELECT count(*) FROM message WHERE sender = '' AND kind = 1 AND state = 1 AND file = 2 AND text = 'Look'", 1);
    assert_eq!(p.hear("small"), "small\n2");
    let sent = std::fs::read(p.dir.join("files/2")).unwrap();
    let made = crate::picture::read(&sent, None).unwrap();
    assert_eq!((made.w, made.h), (1500, 1000)); // Half of it is large enough and quickly read
    std::fs::write(&card, "no picture").unwrap();
    p.screen.give("pick", std::fs::File::open(&card).unwrap().as_raw_fd());
    assert_eq!(p.hear("picked"), "picked\n0");

    // A voice message, heard to its end
    let mut a = wa::message::AudioMessage::default();
    (a.ptt, a.seconds) = (Some(true), Some(1));
    let mut m = wa::Message::default();
    m.audio_message = Field::some(a);
    p.message(ADA, ADA, "V1", 1001, m);
    let voice = crate::play::tests::made("app.ogg", &["-f", "lavfi", "-i", "sine=440:duration=0.6", "-c:a", "libopus"]);
    let id: i64 = p.ask("SELECT max(id) FROM message");
    std::fs::rename(voice, p.dir.join(format!("files/{id}"))).unwrap();
    p.change(&format!("UPDATE message SET file = 2 WHERE id = {id}"));
    p.screen.say(&format!("play\n{id}"));
    p.hear(&format!("audio\n{id}\n0\n0\n0\n"));
    p.hear("audio\n0\n");
    p.until("SELECT heard FROM message WHERE wid = 'V1'", 1);
    assert_eq!(p.ask::<i64>("SELECT count(*) FROM todo WHERE words LIKE 'heard%V1%'"), 1);

    // There is no microphone here. On the phone, there is one.
    p.screen.say("record");
    p.hear("audio\n0\n0\n1\n0");
    p.hear("audio\n0\n0\n0\n0");

    // Some room again. But what isn't sent yet stays.
    p.screen.say("tidy");
    p.until("SELECT count(*) FROM message WHERE file = 2", 1);
    assert!(p.dir.join("files/2").exists() && !p.dir.join("files/1").exists());
    p.hear(&format!("status\n3\n2\n0\n0\n{}\n", sent.len()));
}

#[test]
fn older_messages_and_groups() {
    let mut p = Phone::new("past");
    p.linked();
    let mut c = wa::Conversation::default();
    (c.id, c.name, c.unread_count, c.pinned) = (GROUP.into(), Some("Sailing".into()), Some(1), Some(5));
    for (i, (id, text)) in [("N1", "Ahoy"), ("N2", "Who has the boat?")].into_iter().enumerate() {
        let mut w = wa::WebMessageInfo::default();
        let mut k = wa::MessageKey::default();
        (k.id, k.from_me, k.participant, k.remote_jid) = (Some(id.into()), Some(false), Some(ADA_HIDDEN.into()), Some(GROUP.into()));
        w.key = Field::some(k);
        (w.message, w.message_timestamp, w.push_name) = (Field::some(words(text)), Some(900 + i as u64), Some("Ada".into()));
        let mut h = wa::HistorySyncMsg::default();
        h.message = Field::some(w);
        c.messages.push(h);
    }
    let mut r = wa::HistorySync::default();
    let mut map = wa::PhoneNumberToLIDMapping::default();
    (map.pn_jid, map.lid_jid) = (Some(ADA.into()), Some(ADA_HIDDEN.into()));
    r.phone_number_to_lid_mappings.push(map);
    for part in [Past::Chat(Box::new(c)), Past::Rest(Box::new(r)), Past::End(40)] { p.past.blocking_send(part).ok().unwrap(); }
    assert_eq!(p.hear("status\n3\n2\n0\n40").split('\n').nth(4), Some("40"));
    assert_eq!((p.ask::<i64>("SELECT count(*) FROM message WHERE sender = '447700900123@s.whatsapp.net'"), p.ask::<i64>("SELECT unread FROM chat WHERE grp"), p.ask::<String>("SELECT name FROM chat WHERE grp")), (2, 1, "Sailing".into()));
    assert!(!p.heard.iter().any(|w| w.starts_with("event")));
    p.past.blocking_send(Past::End(100)).ok().unwrap();
    p.hear("status\n3\n2\n0\n-1");

    // By default groups make a sound. If the owner doesn't want that, only when somebody means them.
    p.message(GROUP, ADA_HIDDEN, "N3", 1000, words("Hello?"));
    p.hear("event\n0");
    p.screen.say("choose\n3\n0");
    p.until("SELECT count(*) FROM choice WHERE name = 3 AND value = 0", 1);
    p.forget();
    p.message(GROUP, ADA_HIDDEN, "N4", 1001, words("Nobody?"));
    let mut x = wa::message::ExtendedTextMessage::default();
    let mut i = wa::ContextInfo::default();
    i.mentioned_jid = vec!["999@lid".into()];
    (x.text, x.context_info) = (Some("@999 you?".into()), Field::some(i));
    let mut m = wa::Message::default();
    m.extended_text_message = Field::some(x);
    p.message(GROUP, ADA_HIDDEN, "N5", 1002, m);
    let id: i64 = p.ask("SELECT id FROM message WHERE wid = 'N5'");
    assert_eq!(p.hear("event"), format!("event\n0\n1\n{id}"));
    assert_eq!(p.ask::<i64>("SELECT mentioned FROM chat"), 1);

    // A number that one has a chat with is found at once. One that isn't a number never is.
    p.message(ADA, ADA, "A1", 1003, words("Hi"));
    p.screen.say("find\n07700 900123\n234");
    assert_eq!(p.hear("found"), format!("found\n2\n{}", p.ask::<i64>("SELECT id FROM chat WHERE NOT grp")));
    p.screen.say("find\n12\n234");
    assert_eq!(p.hear("found"), "found\n3\n0");
}

/// The real one, which shows a code to anybody. Nobody takes it, so no account is part of this.
/// cargo test real_whatsapp -- --ignored --nocapture
#[test]
#[ignore = "needs the web"]
fn the_real_whatsapp_gives_a_code() {
    let mut p = Phone::new("real");
    p.screen.say("link\n\n234");
    let end = std::time::Instant::now() + Duration::from_secs(40);
    let code = loop {
        assert!(std::time::Instant::now() < end, "No code came: {:?}", p.heard);
        let Some((w, _)) = p.screen.hear(1000) else { continue };
        if let Some(c) = w.strip_prefix("status\n2").and_then(|w| w.split('\n').nth(5)).filter(|c| !c.is_empty()) { break c.to_string(); }
        p.heard.push(w);
    };
    println!("{} letters that start with {:?}", code.len(), &code[..2]);
    assert!(code.split(',').count() >= 4);
    p.screen.say("nolink");
    p.hear("status\n1");
    // Nothing of it stays.
    std::thread::sleep(Duration::from_millis(1500));
    assert!(!p.dir.join("session.db").exists());
}
