// The whole service, but without a network. The test plays both ends: Signal and
// Telegram, and a shell on the socket.
use super::*;
use crate::net::{Got, Want, Way};
use crate::shell::tests::Screen;
use std::os::fd::{AsRawFd, OwnedFd};
use std::sync::mpsc::{Receiver, channel};

const ADA: &str = "s:ada";
const ADA_HIDDEN: &str = "s:PNI:ada";
const ADA_NUMBER: &str = "+447700900123";
const GROUP: &str = "g:0a0b";
const T_ADA: &str = "t:5";
const T_GROUP: &str = "t:-100";

type Started = (Net, Voice, mpsc::UnboundedReceiver<Ask>);
struct Line { voice: Voice, asks: mpsc::UnboundedReceiver<Ask> }
struct Phone { dir: PathBuf, notes: mpsc::UnboundedSender<Note>, screen: Screen, started: Receiver<Started>, carried: Receiver<OwnedFd>, lines: [Option<Line>; 2], service: Option<std::thread::JoinHandle<()>>, heard: Vec<String> }

fn said(wid: &str, sender: &str, at: i64) -> New { New { wid: wid.into(), sender: sender.into(), order: at, at, text: wid.into(), ..New::default() } }

fn service(dir: &Path) -> (mpsc::UnboundedSender<Note>, Receiver<Started>, Receiver<OwnedFd>, std::thread::JoinHandle<()>) {
    let (notes, noted) = mpsc::unbounded_channel();
    let (start, started) = channel();
    let (carry, carried) = channel();
    let (ready, is_ready) = channel();
    let (d, n) = (dir.to_path_buf(), notes.clone());
    let service = std::thread::spawn(move || {
        tokio::runtime::Builder::new_current_thread().enable_all().build().unwrap().block_on(async move {
            let starter: Starter = Box::new(move |net, dir, voice| { assert!(dir.is_dir()); let (tx, rx) = mpsc::unbounded_channel(); start.send((net, voice, rx)).unwrap(); tx });
            let mut app = App::new(&d, Shell::open(Some(&d.join("socket"))).unwrap(), n, starter).unwrap();
            app.carrier = Box::new(move || { let (ours, theirs) = crate::shell::pair()?; carry.send(theirs).unwrap(); Ok((ours, None)) });
            ready.send(()).unwrap();
            app.run(noted).await;
        })
    });
    is_ready.recv().unwrap();
    (notes, started, carried, service)
}

impl Phone {
    fn new(name: &str) -> Phone {
        let dir = std::env::temp_dir().join(format!("openflip-fc-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let (notes, started, carried, service) = service(&dir);
        let screen = Screen::open(&dir.join("socket"));
        let mut p = Phone { dir, notes, screen, started, carried, lines: [None, None], service: Some(service), heard: vec![] };
        assert!(p.hear("account\n0").starts_with("account\n0\n1\n0\n0\n"));
        assert_eq!(p.hear("status"), "status\n0\n0");
        p
    }
    fn restart(&mut self) {
        self.notes.send(Note::Quit).ok().unwrap();
        for net in NETS { if self.lines[net as usize].is_some() { self.asked(net, |a| matches!(a, Ask::Quit)); self.say(net, Said::Stopped); } }
        self.service.take().unwrap().join().unwrap();
        self.lines = [None, None];
        let (notes, started, carried, service) = service(&self.dir);
        (self.notes, self.started, self.carried, self.service, self.screen) = (notes, started, carried, Some(service), Screen::open(&self.dir.join("socket")));
    }
    fn say(&self, net: Net, said: Said) { self.lines[net as usize].as_ref().unwrap().voice.say(said); }
    /// What the service asks a network, up to the first that fits
    fn asked(&mut self, net: Net, fits: impl Fn(&Ask) -> bool) -> Ask {
        let end = std::time::Instant::now() + Duration::from_secs(5);
        while std::time::Instant::now() < end {
            while let Ok((n, voice, asks)) = self.started.try_recv() { self.lines[n as usize] = Some(Line { voice, asks }); }
            match self.lines[net as usize].as_mut().and_then(|l| l.asks.try_recv().ok()) { Some(a) if fits(&a) => return a, Some(_) => {} None => std::thread::sleep(Duration::from_millis(5)) }
        }
        panic!("The service didn't ask for it");
    }
    fn job(&mut self, net: Net) -> Job { let Ask::Do(id, job) = self.asked(net, |a| matches!(a, Ask::Do(..))) else { unreachable!() }; self.say(net, Said::Did(id, true)); job }
    fn out(&mut self, net: Net) -> net::Out { let Ask::Send(o) = self.asked(net, |a| matches!(a, Ask::Send(_))) else { unreachable!() }; *o }
    /// Everything up to the first that starts so
    fn hear_with(&mut self, start: &str) -> (String, Option<OwnedFd>) {
        let end = std::time::Instant::now() + Duration::from_secs(15);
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
    fn joined(&mut self, net: Net) {
        let n = net as u8;
        self.screen.say(&format!("join\n{n}\n07700 900001\n234"));
        self.asked(net, |a| matches!(a, Ask::Join(w) if w == "+447700900001"));
        self.say(net, Said::In { key: if net == Net::Signal { "s:me".into() } else { "t:1".into() }, name: "Robin".into(), number: "+447700900001".into() });
        self.say(net, Said::Online(Online::Online));
        self.hear(&format!("account\n{n}\n3\n2\n0"));
    }
    fn message(&self, chat: &str, new: New) {
        let (done, wait) = oneshot::channel();
        self.say(Net::of(chat), Said::Message { chat: chat.into(), new: Box::new(new), old: false });
        self.say(Net::of(chat), Said::Kept(done));
        // The network may forget it now, so it has to be there.
        assert!(wait.blocking_recv().unwrap());
    }
    fn ask<T: rusqlite::types::FromSql>(&self, sql: &str) -> T {
        let db = rusqlite::Connection::open_with_flags(self.dir.join("chats.db"), rusqlite::OpenFlags::SQLITE_OPEN_READ_ONLY).unwrap();
        db.busy_timeout(Duration::from_secs(2)).unwrap();
        db.query_row(sql, [], |r| r.get(0)).unwrap_or_else(|e| panic!("{sql}: {e}"))
    }
    fn until(&self, sql: &str, value: i64) {
        for _ in 0..300 { if self.ask::<i64>(sql) == value { return; } std::thread::sleep(Duration::from_millis(10)); }
        panic!("{sql} stays {}", self.ask::<i64>(sql));
    }
}
impl Drop for Phone {
    fn drop(&mut self) {
        self.notes.send(Note::Quit).ok();
        if std::thread::panicking() { return; }
        for l in self.lines.iter_mut().flatten() { while let Some(a) = l.asks.blocking_recv() { if matches!(a, Ask::Quit | Ask::Leave) { l.voice.say(Said::Stopped); break; } } }
        if let Some(s) = self.service.take() && s.join().is_err() { panic!("The service fell over"); }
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
fn joining_step_by_step() {
    let mut p = Phone::new("join");
    p.screen.say("join\n1\n12\n234");
    assert!(p.hear("account\n1\n1\n0\n4").starts_with("account\n1\n1\n0\n4\n")); // That's no number.
    p.screen.say("join\n1\n07700 900001\n234");
    p.asked(Net::Telegram, |a| matches!(a, Ask::Online { on: true, .. }));
    p.asked(Net::Telegram, |a| matches!(a, Ask::Join(n) if n == "+447700900001"));
    p.hear("account\n1\n2\n1\n0\n0");
    p.say(Net::Telegram, Said::Joining(Joining { step: Step::Code, way: Way::Text, other: Way::Call, digits: 5, wait: 60, ..Joining::default() }));
    assert_eq!(p.hear("account\n1\n2\n1\n0\n2"), "account\n1\n2\n1\n0\n2\n1\n2\n5\n60\n-1\n\n\n+447700900001");
    p.screen.say("other-way\n1");
    p.asked(Net::Telegram, |a| matches!(a, Ask::OtherWay));
    p.screen.say("answer\n1\n2\n12345");
    p.asked(Net::Telegram, |a| matches!(a, Ask::Answer(Step::Code, s) if s == "12345"));
    p.hear("account\n1\n2\n1\n0\n0");
    p.say(Net::Telegram, Said::Joining(Joining { step: Step::Password, hint: "The\ncat".into(), trouble: Trouble::Wrong, ..Joining::default() }));
    assert_eq!(p.hear("account\n1\n2\n1\n4\n4").split('\n').nth(11), Some("The cat"));

    // Another number, once the first try is gone
    p.screen.say("join\n1\n07700 900002\n234");
    p.asked(Net::Telegram, |a| matches!(a, Ask::Leave));
    std::thread::sleep(Duration::from_millis(50));
    assert!(p.started.try_recv().is_err());
    p.say(Net::Telegram, Said::Stopped);
    p.lines[1] = None;
    p.asked(Net::Telegram, |a| matches!(a, Ask::Join(n) if n == "+447700900002"));
    p.screen.say("join-stop\n1");
    p.asked(Net::Telegram, |a| matches!(a, Ask::Leave));
    p.hear("account\n1\n1\n0\n0");
    // What the old one still says doesn't count.
    p.say(Net::Telegram, Said::In { key: "t:1".into(), name: "X".into(), number: String::new() });
    p.say(Net::Telegram, Said::Stopped);
    p.lines[1] = None;
    std::thread::sleep(Duration::from_millis(50));
    assert_eq!(p.ask::<i64>("SELECT count(*) FROM choice"), 0);
    p.joined(Net::Telegram);
}

#[test]
fn much_at_once_stays_in_order_and_can_end() {
    let mut p = Phone::new("much");
    p.joined(Net::Signal);
    for i in 1000..1900 { p.say(Net::Signal, Said::Message { chat: ADA.into(), new: Box::new(said(&i.to_string(), ADA, i)), old: false }); }
    let (done, wait) = oneshot::channel();
    p.say(Net::Signal, Said::Kept(done));
    assert!(wait.blocking_recv().unwrap());
    assert_eq!(p.ask::<i64>("SELECT count(*) FROM message"), 900);
    for i in 1900..2000 { p.say(Net::Signal, Said::Message { chat: ADA.into(), new: Box::new(said(&i.to_string(), ADA, i)), old: false }); }
    p.notes.send(Note::Quit).ok().unwrap();
    p.asked(Net::Signal, |a| matches!(a, Ask::Quit));
    assert_eq!(p.ask::<i64>("SELECT count(*) FROM message"), 1000);
    p.say(Net::Signal, Said::Stopped);
}

#[test]
fn words_come_and_go() {
    let mut p = Phone::new("words");
    p.joined(Net::Signal);
    p.say(Net::Signal, Said::Person { key: ADA_HIDDEN.into(), name: String::new(), number: ADA_NUMBER.into(), also: String::new() });
    p.message(ADA_HIDDEN, said("1000", ADA_HIDDEN, 1000));
    assert_eq!(p.hear("event"), "event\n0\n1\n1\n0");
    // Her two addresses are one person. And once more, as after a power cut
    p.say(Net::Signal, Said::Person { key: ADA.into(), name: "Ada".into(), number: String::new(), also: ADA_HIDDEN.into() });
    for _ in 0..2 { p.message(ADA, said("1001", ADA, 1001)); }
    assert_eq!((p.ask::<i64>("SELECT count(*) FROM chat"), p.ask::<i64>("SELECT count(*) FROM message"), p.ask::<i64>("SELECT unread FROM chat")), (1, 2, 2));
    assert_eq!(p.ask::<String>("SELECT name || number FROM person WHERE key = 's:ada'"), format!("Ada{ADA_NUMBER}"));

    p.screen.say("visible\n1\n1\n1");
    p.screen.say("open\n1");
    let list = |w: &[&str]| w.iter().map(|w| (ADA.to_string(), w.to_string())).collect::<Vec<_>>();
    // Nobody hears of it, since the owner never answered her.
    assert_eq!(p.job(Net::Signal), Job::Read { chat: ADA.into(), list: list(&["1001", "1000"]), visible: false });
    p.until("SELECT unread FROM chat", 0);

    p.screen.say("draft\n1\nYes, I");
    p.until("SELECT draft = 'Yes, I' FROM chat", 1);
    p.screen.say("send\n1\n2\nYes, I am.\nSorry!");
    let o = p.out(Net::Signal);
    assert_eq!((o.chat.as_str(), o.text.as_str(), o.quote.as_ref().map(|q| (q.wid.as_str(), q.sender.as_str()))), (ADA, "Yes, I am.\nSorry!", Some(("1001", ADA))));
    assert!(o.wid.parse::<i64>().unwrap() > 1_700_000_000_000);
    assert_eq!(p.ask::<String>("SELECT draft FROM chat"), "");
    // No network, so it goes again by itself after a while.
    p.say(Net::Signal, Said::NotSent { chat: ADA.into(), wid: o.wid.clone(), again: true });
    p.until("SELECT state FROM message WHERE sender = ''", 1);
    p.say(Net::Signal, Said::Online(Online::Connecting));
    p.say(Net::Signal, Said::Online(Online::Online));
    assert_eq!(p.out(Net::Signal).wid, o.wid);
    p.say(Net::Signal, Said::Sent { chat: ADA.into(), was: o.wid.clone(), wid: o.wid.clone(), order: 2000, at: 0, source: vec![] });
    p.until("SELECT state FROM message WHERE sender = ''", 2);
    // Her phone has it. And then she has read it. Signal doesn't say where.
    for (state, want) in [(State::Delivered, 3), (State::Read, 4), (State::Delivered, 4)] {
        p.say(Net::Signal, Said::Receipt { chat: String::new(), wids: vec![o.wid.clone()], who: ADA.into(), state });
        p.until("SELECT state FROM message WHERE sender = ''", want);
    }
    // One that comes while the chat is in front is read at once, and makes no sound.
    p.forget();
    p.message(ADA, said("3000", ADA, 3000));
    assert_eq!(p.job(Net::Signal), Job::Read { chat: ADA.into(), list: list(&["3000"]), visible: true });
    assert_eq!(p.ask::<i64>("SELECT unread FROM chat"), 0);
    // Other words, twice. The second time she names it by the first change.
    for (wid, new, text) in [("3000", "3001", "better"), ("3001", "3002", "best")] { p.say(Net::Signal, Said::Edit { chat: ADA.into(), wid: wid.into(), by: ADA.into(), text: text.into(), new: new.into() }); }
    p.say(Net::Signal, Said::Edit { chat: ADA.into(), wid: "3002".into(), by: "s:eve".into(), text: "worse".into(), new: "3003".into() });
    p.until("SELECT text = 'best' AND edited FROM message WHERE wid = '3000'", 1);
    p.screen.say(&format!("react\n{}\n👍", p.ask::<i64>("SELECT id FROM message WHERE wid = '3000'")));
    let job = p.job(Net::Signal);
    assert!(matches!(&job, Job::React { target, emoji, was } if target.wid == "3000" && emoji == "👍" && was.is_empty()), "{job:?}");
    // She writes, and stops.
    p.say(Net::Signal, Said::Writes { chat: ADA.into(), who: ADA_HIDDEN.into(), on: true });
    assert_eq!(p.hear("typing"), format!("typing\n1\n{ADA}"));
    p.say(Net::Signal, Said::Writes { chat: ADA.into(), who: ADA.into(), on: false });
    assert_eq!(p.hear("typing"), "typing\n1\n");
    assert!(!p.heard.iter().any(|w| w.starts_with("event")));

    // Moved to another phone, so gone from here.
    p.say(Net::Signal, Said::Out(Trouble::Ended));
    p.hear("account\n0\n1\n0\n1");
    p.hear("event\n3\n0\n0\n0");
    p.until("SELECT count(*) FROM message", 0);
    std::thread::sleep(Duration::from_millis(50));
    let file = std::fs::read(p.dir.join("chats.db")).unwrap();
    assert!(!file.windows(5).any(|w| w == b"Sorry") && !file.windows(12).any(|w| w == b"447700900123"));
}

#[test]
fn both_networks_side_by_side() {
    let mut p = Phone::new("both");
    p.joined(Net::Signal);
    p.joined(Net::Telegram);
    // Telegram tells how many are unread.
    p.say(Net::Telegram, Said::Person { key: T_ADA.into(), name: "Ada L".into(), number: ADA_NUMBER.into(), also: String::new() });
    p.say(Net::Telegram, Said::Chat(Box::new(Facts { key: T_ADA.into(), listed: true, unread: Some(3), pinned: Some(1), ..Facts::default() })));
    p.message(T_ADA, said("800", T_ADA, 800));
    p.hear("event\n0\n1\n1\n1");
    assert_eq!(p.ask::<i64>("SELECT unread FROM chat"), 3);
    let page = |list: &[(&str, i64)]| list.iter().map(|(w, at)| said(w, T_ADA, *at)).collect::<Vec<_>>();
    p.say(Net::Telegram, Said::Page { chat: T_ADA.into(), list: page(&[("800", 800), ("700", 700), ("600", 600)]), newest: true, before: 0, start: false });
    p.until("SELECT count(*) FROM message WHERE chat = 1 AND (SELECT older FROM chat WHERE id = 1)", 3);
    p.screen.say("older\n1");
    p.asked(Net::Telegram, |a| matches!(a, Ask::Older { chat, before: 600 } if chat == T_ADA));

    // She's on both. One chat is there already, and Signal has to be asked.
    p.screen.say("find\n07700 900123\n234");
    p.asked(Net::Signal, |a| matches!(a, Ask::Find(n) if n == ADA_NUMBER));
    p.say(Net::Signal, Said::Person { key: ADA_HIDDEN.into(), name: String::new(), number: ADA_NUMBER.into(), also: String::new() });
    p.say(Net::Signal, Said::Found(Ok(Some(ADA_HIDDEN.into()))));
    assert_eq!(p.hear("found"), "found\n2\n2\n1");
    p.screen.say("find\n12\n234");
    assert_eq!(p.hear("found"), "found\n3\n0\n0");
    p.screen.say("find\n07700 900555\n234");
    for net in NETS { p.asked(net, |a| matches!(a, Ask::Find(_))); }
    p.say(Net::Signal, Said::Found(Ok(None)));
    p.say(Net::Telegram, Said::Found(Err(())));
    assert_eq!(p.hear("found"), "found\n4\n0\n0");

    // Telegram takes a message and keeps it until it's gone, even if everything begins anew.
    p.screen.say("send\n1\n0\nHello");
    let o = p.out(Net::Telegram);
    assert!(o.wid.starts_with('~'));
    p.say(Net::Telegram, Said::Took { id: o.id, wid: "801".into() });
    p.until("SELECT count(*) FROM message WHERE wid = '801' AND state = 1", 1);
    p.restart();
    p.asked(Net::Telegram, |a| matches!(a, Ask::Online { .. }));
    p.say(Net::Telegram, Said::Online(Online::Online));
    p.asked(Net::Telegram, |a| matches!(a, Ask::Check { wid, .. } if wid == "801"));
    p.say(Net::Telegram, Said::Sent { chat: T_ADA.into(), was: "801".into(), wid: "900".into(), order: 900, at: 905, source: vec![] });
    p.until("SELECT count(*) FROM message WHERE wid = '900' AND state = 2 AND rank = 900 AND at = 905", 1);
    p.say(Net::Telegram, Said::ReadUntil { chat: T_ADA.into(), order: 900 });
    p.until("SELECT state FROM message WHERE wid = '900'", 4);

    // To the other network, which has to get the file first
    p.asked(Net::Signal, |a| matches!(a, Ask::Online { .. }));
    p.say(Net::Signal, Said::Online(Online::Online));
    let photo = New { kind: Kind::Photo, size: (100, 75), bytes: 1000, small: true, ..said("950", T_ADA, 950) };
    p.message(T_ADA, photo);
    let Ask::Fetch { id, to, .. } = p.asked(Net::Telegram, |a| matches!(a, Ask::Fetch { small: true, .. })) else { unreachable!() };
    std::fs::write(to, jpeg(320, 240)).unwrap();
    p.say(Net::Telegram, Said::Loaded { id, small: true, got: Got::All });
    p.hear(&format!("small\n{id}"));
    assert_eq!(p.ask::<i64>(&format!("SELECT file FROM message WHERE id = {id}")), 0);
    p.screen.say(&format!("forward\n{id}\n2"));
    let Ask::Fetch { to, .. } = p.asked(Net::Telegram, |a| matches!(a, Ask::Fetch { small: false, .. })) else { unreachable!() };
    std::fs::write(to, jpeg(1200, 900)).unwrap();
    p.say(Net::Telegram, Said::Loaded { id, small: false, got: Got::All });
    let o = p.out(Net::Signal);
    assert!(o.here && o.file.exists() && o.forwarded.is_none() && o.kind == Kind::Photo);

    // One leaves, and the other stays.
    p.screen.say("sign-out\n1");
    p.asked(Net::Telegram, |a| matches!(a, Ask::Leave));
    p.until("SELECT count(*) FROM chat", 1);
    assert_eq!(p.ask::<i64>("SELECT name FROM choice"), 100);
    assert!(!p.dir.join(format!("files/{id}")).exists() && o.file.exists());
}

#[test]
fn pictures_and_sounds() {
    let mut p = Phone::new("media");
    p.joined(Net::Signal);
    p.screen.say("visible\n1\n0\n1"); // Not on Wi-Fi, so nothing loads by itself
    p.message(ADA, New { kind: Kind::Photo, text: "The beach".into(), size: (94, 126), preview: jpeg(72, 96), source: b"where".into(), ..said("P1", ADA, 1000) });
    p.hear("event");
    p.screen.say("small\n1");
    assert_eq!(p.hear("small"), "small\n1");
    let (w, h): (i64, i64) = (p.ask("SELECT width FROM message"), p.ask("SELECT height FROM message"));
    assert_eq!((std::fs::metadata(p.dir.join("small/1")).unwrap().len() as i64, h), (w * h * 2, 126));

    // The large one: first the little picture, and the file when it's there.
    p.screen.say("show\n1\n240\n280\n1\n50\n50\n0");
    let (_, memory) = p.hear_with("screen");
    assert!(p.hear("shown").starts_with("shown\n240\n280\n"));
    let Ask::Fetch { to, source, .. } = p.asked(Net::Signal, |a| matches!(a, Ask::Fetch { .. })) else { unreachable!() };
    assert_eq!(source, b"where");
    std::fs::write(to, jpeg(1200, 1600)).unwrap();
    p.say(Net::Signal, Said::Loaded { id: 1, small: false, got: Got::All });
    p.until("SELECT file FROM message", 2);
    p.screen.say("show\n0\n0\n0\n0\n0\n0\n0");
    p.forget();
    p.screen.say("show\n1\n240\n280\n2\n0\n50\n0");
    let slot: usize = p.hear("shown").rsplit('\n').next().unwrap().parse().unwrap();
    let map = unsafe { libc::mmap(std::ptr::null_mut(), crate::screen::BYTES, libc::PROT_READ, libc::MAP_SHARED, memory.unwrap().as_raw_fd(), 0) };
    let pixel = unsafe { *map.cast::<u16>().add(slot * crate::screen::PIXELS + 240 * 140 + 120) };
    assert_eq!(pixel >> 11 & 31, 9, "{pixel:04x}"); // 120 of 420 from the left, at twice the size

    // One from the memory card, to look at and then to send
    let card = p.dir.join("card.jpg");
    std::fs::write(&card, jpeg(3000, 2000)).unwrap();
    p.screen.give("pick", std::fs::File::open(&card).unwrap().as_raw_fd());
    assert_eq!(p.hear("picked"), "picked\n1\n0");
    p.screen.say("show\n-1\n240\n280\n1\n50\n50\n0");
    p.hear("shown\n240\n280");
    p.screen.say("picked\n1\n1\nLook");
    let o = p.out(Net::Signal);
    assert_eq!((o.kind, o.text.as_str(), o.size, o.here, o.quote.map(|q| q.wid)), (Kind::Photo, "Look", (1500, 1000), true, Some("P1".into())));
    assert_eq!(p.hear("small\n2"), "small\n2");
    assert!(o.preview.len() < 4000 && crate::picture::read(&std::fs::read(&o.file).unwrap(), None).unwrap().w == 1500);
    // A film goes as it is.
    let film = crate::play::tests::made("app.mp4", &["-f", "lavfi", "-i", "testsrc=size=320x180:rate=25:duration=1", "-c:v", "libx264", "-pix_fmt", "yuv420p"]);
    p.screen.give("pick", std::fs::File::open(&film).unwrap().as_raw_fd());
    assert_eq!(p.hear("picked"), "picked\n1\n1");
    p.screen.say("picked\n1\n0\n");
    let o = p.out(Net::Signal);
    assert_eq!((o.kind, o.size, o.seconds, std::fs::read(&o.file).unwrap() == std::fs::read(&film).unwrap()), (Kind::Video, (320, 180), 1, true));
    let _ = std::fs::remove_file(film);

    // For one look
    p.screen.say("show\n0\n0\n0\n0\n0\n0\n0");
    p.message(ADA, New { kind: Kind::Photo, once: true, source: b"once".into(), ..said("O1", ADA, 1001) });
    let id: i64 = p.ask("SELECT max(id) FROM message");
    p.screen.say(&format!("show\n{id}\n240\n280\n1\n50\n50\n0"));
    let Ask::Fetch { to, .. } = p.asked(Net::Signal, |a| matches!(a, Ask::Fetch { .. })) else { unreachable!() };
    std::fs::write(to, jpeg(300, 300)).unwrap();
    p.say(Net::Signal, Said::Loaded { id, small: false, got: Got::All });
    p.hear("shown\n240\n280");
    p.screen.say("show\n0\n0\n0\n0\n0\n0\n0");
    assert!(matches!(p.job(Net::Signal), Job::Read { .. } | Job::Heard { .. }));
    p.until(&format!("SELECT file = 3 AND source IS NULL FROM message WHERE id = {id}"), 1);
    assert!(!p.dir.join(format!("files/{id}")).exists());

    // A voice message, heard once
    p.message(ADA, New { kind: Kind::Voice, seconds: 1, ..said("V1", ADA, 1002) });
    let id: i64 = p.ask("SELECT max(id) FROM message");
    p.screen.say(&format!("play\n{id}"));
    let Ask::Fetch { to, .. } = p.asked(Net::Signal, |a| matches!(a, Ask::Fetch { .. })) else { unreachable!() };
    let voice = crate::play::tests::made("app.ogg", &["-f", "lavfi", "-i", "sine=440:duration=0.6", "-c:a", "libopus"]);
    std::fs::rename(voice, to).unwrap();
    p.say(Net::Signal, Said::Loaded { id, small: false, got: Got::All });
    p.hear(&format!("audio\n{id}\n0\n0\n0\n"));
    p.hear("audio\n0\n");
    p.until("SELECT heard FROM message WHERE wid = 'V1'", 1);

    // There is no microphone here. On the phone, there is one.
    p.screen.say("record");
    p.hear("audio\n0\n0\n1\n0");
    p.hear("audio\n0\n0\n0\n0");

    // Some room again. But what isn't sent yet stays.
    p.screen.say("tidy");
    p.until("SELECT count(*) FROM message WHERE file = 2", 2);
    assert!(p.dir.join("files/2").exists() && p.dir.join("files/3").exists() && !p.dir.join("files/1").exists());
}

#[test]
fn photos_and_films_of_the_camera() {
    let mut p = Phone::new("camera");
    p.joined(Net::Signal);
    p.screen.say("visible\n1\n1\n1");
    p.message(ADA, said("A1", ADA, 1000));
    p.screen.say("camera\n1");
    p.screen.say("show\n-2\n240\n260\n1\n50\n50\n0");
    assert_eq!(p.hear("camera"), "camera\n1\n0\n0\n0");
    let (_, memory) = p.hear_with("screen");
    let map = unsafe { libc::mmap(std::ptr::null_mut(), crate::screen::BYTES, libc::PROT_READ, libc::MAP_SHARED, memory.unwrap().as_raw_fd(), 0) }.cast::<u16>();
    let slot: usize = p.hear("shown\n240\n260").rsplit('\n').next().unwrap().parse().unwrap();
    let column: Vec<u16> = (0..260).map(|y| unsafe { *map.add(slot * crate::screen::PIXELS + 240 * y + 120) }).collect();
    assert!(column[..130].iter().all(|&c| c != 0x1f) && column[130..].iter().all(|&c| c != 0xf800), "the middle of it");

    // A photo. The shell lets go of the camera at once, but it's still made.
    p.screen.say("snap");
    p.screen.say("show\n0\n0\n0\n0\n0\n0\n0");
    p.screen.say("camera\n0");
    assert_eq!(p.hear("picked"), "picked\n1\n0");
    p.screen.say("show\n-1\n240\n280\n1\n50\n50\n0");
    p.hear("shown\n240\n280");
    p.screen.say("picked\n1\n0\n");
    let o = p.out(Net::Signal);
    assert_eq!((o.kind, o.size), (Kind::Photo, (600, 800)));
    let photo = crate::picture::read(&std::fs::read(&o.file).unwrap(), None).unwrap();
    let at = |y: usize| &photo.data[(y * photo.w + photo.w / 2) * 3..][..3];
    assert!(at(100)[0] > 200 && at(100)[2] < 50 && at(700)[2] > 200 && at(700)[0] < 50, "upright");

    // A film
    p.screen.say("camera\n1");
    assert_eq!(p.hear("camera"), "camera\n1\n0\n0\n0");
    p.screen.say("film\n1");
    assert!(p.hear("camera").starts_with("camera\n1\n0\n1\n"));
    std::thread::sleep(Duration::from_millis(900));
    p.screen.say("film\n0");
    p.screen.say("camera\n0");
    assert_eq!(p.hear("picked"), "picked\n1\n1");
    p.screen.say("picked\n1\n0\nHere");
    let o = p.out(Net::Signal);
    assert_eq!((o.kind, o.size, o.text.as_str()), (Kind::Video, (240, 320), "Here"));
    assert!((1..=2).contains(&o.seconds));
    assert!(crate::picture::read(&o.preview, None).is_some_and(|p| (p.w, p.h) == (240, 320) && o.preview.len() < 20000), "{}", o.preview.len());

    // Nobody looks any more, so the camera goes off, and what was filmed goes too.
    p.screen.say("camera\n1");
    p.hear("camera\n1\n0\n0");
    p.screen.say("film\n1");
    p.hear("camera\n1\n0\n1");
    p.screen.say("visible\n0\n1\n1");
    std::thread::sleep(Duration::from_millis(300));
    p.forget();
    assert!(p.screen.hear(200).is_none() && !p.dir.join("files/picked.part").exists() && !p.dir.join("files/picked.rough").exists());
}

#[test]
fn short_films_go_to_either_network() {
    let mut p = Phone::new("gifs");
    p.joined(Net::Signal);
    p.screen.say("visible\n1\n1\n1");
    p.message(ADA, said("A1", ADA, 1000));
    let chat: i64 = p.ask("SELECT max(id) FROM chat");
    // It's Telegram that finds them.
    p.screen.say("gifs\ncat");
    assert_eq!(p.hear("gifs"), "gifs\n4\n0");
    p.joined(Net::Telegram);
    p.screen.say("gifs\ncat");
    let Ask::Films(turn, words) = p.asked(Net::Telegram, |a| matches!(a, Ask::Films(..))) else { unreachable!() };
    assert_eq!(words, "cat");
    let film = |small, file| net::Film { size: (320, 180), seconds: 1, bytes: 5000, small, file };
    p.say(Net::Telegram, Said::Films(turn - 1, None)); // An older one
    p.say(Net::Telegram, Said::Films(turn, Some(vec![film(31, 30), film(40, 40), net::Film { bytes: 1 << 30, ..film(50, 50) }])));
    assert_eq!(p.hear("gifs"), "gifs\n2\n2");
    let made = crate::play::tests::made("gifs.mp4", &["-f", "lavfi", "-i", "testsrc=size=320x180:rate=25:duration=1", "-c:v", "libx264", "-pix_fmt", "yuv420p"]);
    for n in 0..2 {
        p.screen.say(&format!("gif-show\n{n}"));
        let Ask::Film { what, file, to } = p.asked(Net::Telegram, |a| matches!(a, Ask::Film { .. })) else { unreachable!() };
        assert_eq!((what, file), (Want::Look { turn, n }, [31, 40][n]));
        std::fs::copy(&made, to).unwrap();
        p.say(Net::Telegram, Said::FilmHere(what, true));
    }
    // There's no chip here that decodes them, so they have no pictures.
    std::thread::sleep(Duration::from_millis(300));

    // The first was only a small one. The message waits for the whole.
    p.screen.say(&format!("gif\n{chat}\n0\n0"));
    let Ask::Film { what: what @ Want::Send(id), file: 30, to } = p.asked(Net::Telegram, |a| matches!(a, Ask::Film { .. })) else { panic!() };
    p.until("SELECT count(*) FROM message WHERE kind = 10 AND state = 1", 1);
    std::fs::copy(&made, to).unwrap();
    p.say(Net::Telegram, Said::FilmHere(what, true));
    let o = p.out(Net::Signal);
    assert_eq!((o.id, o.kind, o.size, o.here, std::fs::read(&o.file).unwrap() == std::fs::read(&made).unwrap()), (id, Kind::Gif, (320, 180), true, true));
    // The second is here already.
    p.screen.say(&format!("gif\n{chat}\n0\n1"));
    let o = p.out(Net::Signal);
    assert!(o.kind == Kind::Gif && o.here && o.file.exists());
    // One that doesn't come
    p.screen.say(&format!("gif\n{chat}\n0\n0"));
    let Ask::Film { what: what @ Want::Send(id), .. } = p.asked(Net::Telegram, |a| matches!(a, Ask::Film { .. })) else { panic!() };
    p.say(Net::Telegram, Said::FilmHere(what, false));
    p.until(&format!("SELECT state FROM message WHERE id = {id}"), State::Failed as i64);
    p.screen.say("gifs\n");
    p.asked(Net::Telegram, |a| matches!(a, Ask::Films(..)));
    assert!(!std::fs::read_dir(p.dir.join("files")).unwrap().flatten().any(|f| f.file_name().to_str().unwrap().ends_with(".gif")));
    let _ = std::fs::remove_file(made);
}

#[test]
fn groups_and_who_makes_a_sound() {
    let mut p = Phone::new("groups");
    p.joined(Net::Signal);
    p.say(Net::Signal, Said::Chat(Box::new(Facts { key: GROUP.into(), group: true, name: Some("Sailing".into()), members: Some(vec![(ADA.into(), true), (String::new(), false)]), may_add: Some(true), ..Facts::default() })));
    p.message(GROUP, said("N3", ADA, 1000));
    p.hear("event\n0");
    // By default groups make a sound. If the owner doesn't want that, only when somebody means them.
    p.screen.say("choose\n3\n0");
    p.until("SELECT count(*) FROM choice WHERE name = 3 AND value = 0", 1);
    p.forget();
    p.message(GROUP, said("N4", ADA, 1001));
    p.message(GROUP, New { mentions: true, ..said("N5", ADA, 1002) });
    assert_eq!(p.hear("event"), format!("event\n0\n1\n{}\n0", p.ask::<i64>("SELECT id FROM message WHERE wid = 'N5'")));
    assert_eq!(p.ask::<i64>("SELECT mentioned FROM chat"), 1);

    // Nobody hears from somebody who is blocked, not even in a group.
    p.say(Net::Signal, Said::Chat(Box::new(Facts { key: "s:eve".into(), ..Facts::default() })));
    p.until("SELECT count(*) FROM chat", 2);
    p.screen.say(&format!("mark\n{}\nblock\n1", 2));
    p.until("SELECT blocked FROM chat WHERE id = 2", 1);
    p.message(GROUP, said("N6", "s:eve", 1003));
    p.message("s:eve", said("E1", "s:eve", 1003));
    assert_eq!(p.ask::<i64>("SELECT count(*) FROM message"), 3);

    // Another member, one fewer, and a new group
    while !matches!(p.job(Net::Signal), Job::Mark { what: Mark::Block, on: true, .. }) {}
    p.screen.say("group-add\n1\n234\n07700 900123");
    assert_eq!(p.job(Net::Signal), Job::Add { chat: GROUP.into(), number: ADA_NUMBER.into() });
    p.screen.say(&format!("group-remove\n1\n{}", p.ask::<i64>("SELECT id FROM person WHERE key = 's:ada'")));
    assert_eq!(p.job(Net::Signal), Job::Remove { chat: GROUP.into(), who: ADA.into() });
    p.screen.say("group\n0\n234\nRowing\n07700 900123\n07700 900124");
    let Ask::Group { name, numbers } = p.asked(Net::Signal, |a| matches!(a, Ask::Group { .. })) else { unreachable!() };
    assert_eq!((name.as_str(), numbers.len()), ("Rowing", 2));
    p.say(Net::Signal, Said::Chat(Box::new(Facts { key: "g:0c".into(), group: true, name: Some(name), ..Facts::default() })));
    p.say(Net::Signal, Said::Found(Ok(Some("g:0c".into()))));
    assert_eq!(p.hear("found"), "found\n2\n3\n0");

    // A job that never works is given up. Without a network it waits.
    p.screen.say("leave\n1");
    for _ in 0..TRIES {
        let Ask::Do(id, _) = p.asked(Net::Signal, |a| matches!(a, Ask::Do(..))) else { unreachable!() };
        p.say(Net::Signal, Said::Did(id, false));
        for o in [Online::Connecting, Online::Online] { p.say(Net::Signal, Said::Online(o)); }
    }
    p.until("SELECT count(*) FROM todo", 0);

    // Telegram's missed call
    p.joined(Net::Telegram);
    p.say(Net::Telegram, Said::Chat(Box::new(Facts { key: T_GROUP.into(), group: true, ..Facts::default() })));
    p.message(T_ADA, New { kind: Kind::Call, video: true, ..said("C1", T_ADA, 1004) });
    p.hear(&format!("event\n2\n{}", p.ask::<i64>("SELECT id FROM chat WHERE key = 't:5'")));
}

#[test]
fn what_disappears() {
    let mut p = Phone::new("vanish");
    p.joined(Net::Signal);
    p.message(ADA, New { vanish: 1, ..said("D1", ADA, 1000) });
    p.screen.say("visible\n1\n1\n1");
    p.screen.say("open\n1");
    p.until("SELECT ends > 0 FROM message", 1);
    p.until("SELECT count(*) FROM message", 0);
    p.screen.say("vanish\n1\n3600");
    while !matches!(p.job(Net::Signal), Job::Vanish { seconds: 3600, .. }) {}
    p.screen.say("send\n1\n0\nsoon");
    assert_eq!(p.out(Net::Signal).vanish, 3600);
}

/// Where the process that carries a call would be
struct Carried(Screen);
impl Carried {
    fn say(&self, w: &crate::carry::Word) { self.0.say(&serde_json::to_string(w).unwrap()); }
    fn hear(&self) -> Option<crate::carry::Order> { self.0.hear(3000).filter(|w| !w.0.is_empty()).map(|w| serde_json::from_str(&w.0).unwrap()) }
}
impl Phone {
    fn carries(&self) -> Carried { Carried(Screen(self.carried.recv_timeout(Duration::from_secs(5)).unwrap())) }
    fn call(&self, c: net::Called) { self.say(Net::Signal, Said::Call(c)); }
    fn tells(&mut self) -> (String, u64, crate::carry::Part) {
        let Ask::Call(net::Calling::Tell { who, id, part, .. }) = self.asked(Net::Signal, |a| matches!(a, Ask::Call(net::Calling::Tell { .. }))) else { unreachable!() };
        (who, id, part)
    }
}

#[test]
fn calls() {
    use crate::carry::{Bytes, Order, Over, Part, Word};
    use crate::net::Called;
    let hear = |who: &str, id, part, age| Called::Hear { who: who.into(), id, device: 1, part, theirs: Bytes(vec![1]), mine: Bytes(vec![2]), age };
    let offer = || Part::Offer { video: false, opaque: Bytes(vec![7]) };
    let mut p = Phone::new("calls");
    p.joined(Net::Signal);
    p.message(ADA, said("1000", ADA, 1000));

    // From somebody whom the owner never wrote to: it doesn't ring, but the chat has it.
    p.call(hear(ADA, 1, offer(), 0));
    assert_eq!(p.tells(), (ADA.into(), 1, Part::Hangup { kind: 4, device: 1 }));
    p.hear("event\n2\n1");
    p.until("SELECT count(*) FROM message WHERE kind = 11 AND sender = 's:ada' AND seconds = 0", 1);

    p.screen.say("dial\n1\n1");
    let line = p.carries();
    let Some(Order::Dial { who, id, video: true }) = line.hear() else { panic!() };
    assert_eq!(who, ADA);
    assert!(p.hear("call").ends_with("\n1\n1\n0\n1\n0\n0\n0\n0\n1\n0"), "{:?}", p.heard.last());
    p.asked(Net::Signal, |a| matches!(a, Ask::Call(net::Calling::Ways)));
    p.call(Called::Ways(vec![]));
    assert_eq!(line.hear(), Some(Order::Ways { servers: vec![], relayed: true, little: false }));
    line.say(&Word::Tell { who: ADA.into(), id, device: None, part: offer() });
    assert_eq!(p.tells(), (ADA.into(), id, offer()));
    p.call(Called::Told { id, fine: true });
    assert_eq!(line.hear(), Some(Order::Told { id, fine: true }));
    line.say(&Word::RingsThere);
    p.hear("call\n1\n1\n2");
    assert_eq!(line.hear(), Some(Order::Rings(true)));
    // Another one calls meanwhile.
    p.message("s:bo", said("2000", "s:bo", 2000));
    p.screen.say("send\n2\n0\nhello");
    let out = p.out(Net::Signal);
    p.say(Net::Signal, Said::Sent { chat: "s:bo".into(), was: out.wid.clone(), wid: out.wid, order: 2001, at: 0, source: vec![] });
    p.call(hear("s:bo", 5, offer(), 0));
    assert_eq!(p.tells(), ("s:bo".into(), 5, Part::Busy));
    p.hear("event\n2\n2");
    line.say(&Word::Talks);
    assert_ne!(p.hear("call\n1\n1\n5").rsplit('\n').next(), Some("0"));
    assert_eq!(line.hear(), Some(Order::Rings(false)));
    // A shell that comes back sees the call and its picture.
    line.0.give(&serde_json::to_string(&Word::Screen { own: false }).unwrap(), std::fs::File::open("/dev/null").unwrap().as_raw_fd());
    assert!(p.hear_with("screen\n1").1.is_some());
    p.screen = Screen::open(&p.dir.join("socket"));
    p.hear("call\n1\n1\n5");
    assert!(p.hear_with("screen\n1").1.is_some());
    p.screen.say("call-camera\n1");
    assert_eq!(line.hear(), Some(Order::Camera(true)));
    line.say(&Word::OwnCamera(false)); // There is none.
    assert!(p.hear("call\n1\n1\n5\n0\n1\n0").len() > 1);
    assert_eq!(line.hear(), Some(Order::Camera(false)));
    p.screen.say("hang-up");
    assert_eq!(line.hear(), Some(Order::HangUp));
    line.say(&Word::Tell { who: ADA.into(), id, device: None, part: Part::Hangup { kind: 0, device: 1 } });
    line.say(&Word::Over(Over::HungUp));
    p.tells();
    p.until("SELECT count(*) FROM message WHERE kind = 11 AND sender = '' AND seconds > 0 AND video AND state = 2", 1);
    p.hear("call\n1\n1\n7\n0");
    p.hear("call\n1\n1\n0");
    assert_eq!(line.hear(), None);

    // Now that they know each other, it rings. The owner declines, and it isn't missed.
    p.forget();
    p.call(hear(ADA, 9, offer(), 2));
    let line = p.carries();
    assert!(matches!(line.hear(), Some(Order::Hear { id: 9, age: 2, .. })));
    p.call(hear(ADA, 9, Part::Ice(vec![]), 2));
    assert!(matches!(line.hear(), Some(Order::Hear { part: Part::Ice(_), .. })));
    line.say(&Word::Rings { video: false });
    p.hear("call\n2\n1\n3");
    p.screen.say("hang-up");
    assert_eq!(line.hear(), Some(Order::HangUp));
    p.hear("call\n2\n1\n7");
    p.until("SELECT count(*) FROM message WHERE kind = 11 AND sender = 's:ada' AND seconds = 0 AND heard", 1);
    // The next one comes at once, and its process falls over before it rings.
    p.call(hear(ADA, 10, offer(), 0));
    drop(p.carries());
    p.hear("event\n2\n1");
    // This one rang while the phone was off.
    p.call(hear(ADA, 11, offer(), 900));
    p.hear("event\n2\n1");
    assert!(!p.heard.iter().any(|w| w.starts_with("call\n3")), "{:?}", p.heard);
    assert_eq!(p.ask::<i64>(&format!("SELECT count(*) FROM message WHERE chat = 1 AND kind = 11 AND at < {}", now() - 800)), 1);
    assert_eq!(p.ask::<i64>("SELECT unread FROM chat WHERE id = 1"), 4);
}

/// Telegram sets up the call, and its process only comes to speak with both.
#[test]
fn calls_of_telegram() {
    use crate::carry::{Agreed, Bytes, Order, Over, Word};
    use crate::net::{Called, Calling};
    let asked = |p: &mut Phone| { let Ask::Call(c) = p.asked(Net::Telegram, |a| matches!(a, Ask::Call(_))) else { unreachable!() }; c };
    let call = |p: &Phone, c| p.say(Net::Telegram, Said::Call(c));
    let agreed = Agreed { outgoing: true, key: Bytes(vec![1; 256]), version: "11.0.0".into(), more: String::new(), direct: false, relays: vec![], connect: 30., quiet: 10. };
    let mut p = Phone::new("calls-telegram");
    p.joined(Net::Telegram);
    p.message(T_ADA, said("1", T_ADA, 1000));

    p.screen.say("dial\n1\n0");
    let line = p.carries();
    p.hear("call\n1\n1\n1");
    let Calling::Ring { who, id, video: false } = asked(&mut p) else { panic!() };
    assert_eq!(who, T_ADA);
    call(&p, Called::RingsThere(id));
    p.hear("call\n1\n1\n2");
    assert_eq!(line.hear(), Some(Order::Rings(true)));
    call(&p, Called::Joins(id));
    p.hear("call\n1\n1\n4");
    assert_eq!(line.hear(), Some(Order::Rings(false)));
    call(&p, Called::Begin(id, Box::new(agreed.clone())));
    assert_eq!(line.hear(), Some(Order::Begin { agreed: agreed.clone(), little: false }));
    line.say(&Word::Signal(Bytes(vec![1])));
    assert!(matches!(asked(&mut p), Calling::Signal(i, d) if i == id && d.0 == [1]));
    call(&p, Called::Signal(id, Bytes(vec![2])));
    assert_eq!(line.hear(), Some(Order::Signal(Bytes(vec![2]))));
    line.say(&Word::Talks);
    p.hear("call\n1\n1\n5");
    // Another one calls meanwhile.
    call(&p, Called::Rings { who: "t:6".into(), id: 6, video: false });
    assert!(matches!(asked(&mut p), Calling::HangUp { id: 6, seconds: 0, busy: true, .. }));
    line.say(&Word::Over(Over::Failed));
    p.hear("call\n1\n1\n7\n5");
    assert!(matches!(asked(&mut p), Calling::HangUp { id: i, seconds: 1.., lost: true, busy: false } if i == id));
    call(&p, Called::Over(id, Over::HungUp));
    p.hear("call\n1\n1\n0");

    p.forget();
    call(&p, Called::Rings { who: T_ADA.into(), id: 7, video: true });
    let line = p.carries();
    p.hear("call\n2\n1\n3\n0\n1\n0");
    p.screen.say("pick-up");
    p.hear("call\n2\n1\n4");
    assert!(matches!(asked(&mut p), Calling::PickUp(7)));
    call(&p, Called::Begin(7, Box::new(agreed)));
    assert!(matches!(line.hear(), Some(Order::Begin { .. })));
    call(&p, Called::Over(7, Over::HungUp));
    p.hear("call\n2\n1\n7\n0");
    // Telegram writes the chat's lines about them.
    assert_eq!(p.ask::<i64>("SELECT count(*) FROM message"), 1);
}

#[test]
fn a_phone_that_sleeps_keeps_its_connections() {
    let mut p = Phone::new("asleep");
    let rest = |p: &mut Phone, awake: u8| -> i64 { p.hear(&format!("awake\n{awake}")).split('\n').nth(2).unwrap().parse().unwrap() };
    for net in NETS { p.joined(net); }
    assert!(p.heard.iter().any(|w| w == "awake\n1\n0"));
    // All is there, so it may sleep, and wakes before Signal would hang up.
    for net in NETS { p.say(net, Said::CaughtUp); }
    assert!((3..=5).contains(&rest(&mut p, 0)));
    std::thread::sleep(Duration::from_millis(400));
    p.screen.say("look");
    p.asked(Net::Signal, |a| matches!(a, Ask::Look));
    // An answer within a moment doesn't keep the phone awake. One that takes longer does.
    p.say(Net::Signal, Said::There);
    assert!((4..=5).contains(&rest(&mut p, 0)));
    std::thread::sleep(Duration::from_millis(400));
    p.screen.say("look");
    p.asked(Net::Signal, |a| matches!(a, Ask::Look));
    rest(&mut p, 1);
    p.say(Net::Signal, Said::There);
    rest(&mut p, 0);
    // Telegram's turn comes later.
    while let Ok(a) = p.lines[1].as_mut().unwrap().asks.try_recv() { assert!(!matches!(a, Ask::Look)); }
    // The connection broke off. The phone waits for the next one, and for what came meanwhile.
    p.say(Net::Signal, Said::Online(Online::Connecting));
    rest(&mut p, 1);
    p.say(Net::Signal, Said::Online(Online::Online));
    p.say(Net::Signal, Said::CaughtUp);
    rest(&mut p, 0);
}
