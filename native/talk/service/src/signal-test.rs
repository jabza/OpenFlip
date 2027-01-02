use super::files::{Opener, Wrong};
use super::hear::{self, Head};
use super::tell;
use crate::net::Out;
use crate::store::{Kind, New, Quote};
use aes::cipher::{BlockModeEncrypt, KeyIvInit, block_padding::Pkcs7};
use hmac::{Hmac, KeyInit, Mac};
use libsignal_service::proto::body_range::AssociatedValue;
use libsignal_service::proto::data_message::{self, Contact, PollCreate, Sticker, contact};
use libsignal_service::proto::{AttachmentPointer, BodyRange, DataMessage, attachment_pointer};
use sha2::{Digest, Sha256};

const ME: &str = "s:9d0652a3-dcc3-4d11-975f-74d61598733f";
const ADA: &str = "s:796abedb-ca4e-4f18-8803-1fde5b921f9f";

fn head() -> Head { Head { from: ADA.into(), device: 1, at: 1_700_000_000_123, server: 1_700_000_000_456, ..Head::default() } }
fn called(who: &str) -> Option<String> { match who { ME => Some("Robin".into()), ADA => Some("Ada".into()), _ => None } }
fn heard(d: DataMessage) -> Vec<New> { hear::message(&d, &head(), ME, &called) }
fn text(words: &str) -> DataMessage { DataMessage { body: Some(words.into()), ..DataMessage::default() } }
fn mention(start: u32, who: &str) -> BodyRange { BodyRange { start: Some(start), length: Some(1), associated_value: Some(AssociatedValue::MentionAci(who[2..].into())) } }
fn file(kind: &str, flags: u32) -> AttachmentPointer { AttachmentPointer { content_type: Some(kind.into()), size: Some(5000), width: Some(4000), height: Some(3000), flags: Some(flags), ..AttachmentPointer::default() } }

#[test]
fn people_are_named() {
    // They count in UTF-16, where this face is two.
    let m = heard(DataMessage { body_ranges: vec![mention(3, ADA), mention(9, ME)], ..text("😀 \u{fffc} and \u{fffc}!") });
    assert_eq!((m[0].text.as_str(), m[0].mentions), ("😀 @Ada and @Robin!", true));
    let m = heard(DataMessage { body_ranges: vec![mention(0, ADA)], ..text("\u{fffc} there?") });
    assert_eq!((m[0].text.as_str(), m[0].mentions), ("@Ada there?", false));
    // One that points past the end changes nothing.
    assert_eq!(heard(DataMessage { body_ranges: vec![mention(90, ADA)], ..text("Hi") })[0].text, "Hi");
}

#[test]
fn places() {
    for (link, rest) in [("https://maps.google.com/maps?q=53.55%2C9.99", ""), ("The boat\nhttps://maps.google.com/maps?q=53.55,9.99&z=3", "The boat"), ("https://maps.apple.com/?ll=53.55,9.99", "")] {
        let m = heard(text(link));
        assert_eq!((m[0].kind, m[0].place, m[0].text.as_str()), (Kind::Place, (53.55, 9.99), rest), "{link}");
    }
    for link in ["https://maps.google.com/maps?q=the+boat", "https://maps.google.com/maps?q=153.5,9.9", "https://example.org/?q=53.55,9.99"] { assert_eq!(heard(text(link))[0].kind, Kind::Words, "{link}"); }
    // What the owner sends is read the same way by whoever gets it.
    let out = Out { kind: Kind::Place, text: "The boat".into(), place: (53.55, -9.99), ..Out::default() };
    let m = heard(tell::words(&out, ME));
    assert_eq!((m[0].kind, m[0].place, m[0].text.as_str()), (Kind::Place, (53.55, -9.99), "The boat"));
}

#[test]
fn files_come_one_by_one() {
    let (voice, gif) = (attachment_pointer::Flags::VoiceMessage as u32, attachment_pointer::Flags::Gif as u32);
    let m = heard(DataMessage { attachments: vec![file("image/jpeg", 0), file("video/mp4", gif), file("audio/aac", voice), file("application/pdf", 0), file("text/x-signal-plain", 0)], ..text("All of them") });
    assert_eq!(m.iter().map(|m| m.kind).collect::<Vec<_>>(), [Kind::Photo, Kind::Gif, Kind::Voice, Kind::File]);
    assert_eq!(m.iter().map(|m| m.wid.as_str()).collect::<Vec<_>>(), ["1700000000123", "1700000000123/2", "1700000000123/3", "1700000000123/4"]);
    assert_eq!((m[0].text.as_str(), m[1].text.as_str()), ("All of them", ""));
    assert!(m[0].size.0 <= 240 && m[0].size.0 > m[0].size.1, "{:?}", m[0].size);
    let m = heard(DataMessage { is_view_once: Some(true), attachments: vec![file("image/jpeg", 0)], ..DataMessage::default() });
    assert!(m[0].once);
}

#[test]
fn other_kinds() {
    let name = contact::Name { given_name: Some("Cy".into()), family_name: Some("Lee".into()), ..Default::default() };
    let m = heard(DataMessage { contact: vec![Contact { name: Some(name), number: vec![contact::Phone { value: Some("+44 7700 900003".into()), ..Default::default() }], ..Contact::default() }], ..DataMessage::default() });
    assert_eq!((m[0].kind, m[0].text.as_str(), m[0].name.as_str()), (Kind::Person, "Cy Lee", "+447700900003"));
    let m = heard(DataMessage { poll_create: Some(PollCreate { question: Some("Tea?".into()), allow_multiple: Some(true), options: vec!["Yes".into(), "No".into()], ..PollCreate::default() }), ..DataMessage::default() });
    assert_eq!((m[0].kind, m[0].many, m[0].options.len()), (Kind::Poll, true, 2));
    let m = heard(DataMessage { sticker: Some(Sticker { emoji: Some("🦆".into()), data: Some(file("image/webp", 0)), ..Sticker::default() }), ..DataMessage::default() });
    assert_eq!((m[0].kind, m[0].text.as_str()), (Kind::Sticker, "🦆"));
    // From a newer Signal than this one knows
    assert_eq!(heard(DataMessage { required_protocol_version: Some(99), ..DataMessage::default() })[0].kind, Kind::Unknown);
    assert!(heard(DataMessage::default()).is_empty());
}

#[test]
fn answers_both_ways() {
    let out = Out { kind: Kind::Words, text: "Yes".into(), quote: Some(Quote { wid: "1700000000001".into(), sender: ADA.into(), kind: Kind::Photo, text: "Look".into() }), ..Out::default() };
    let q = heard(tell::words(&out, ME)).remove(0).quote.expect("an answer");
    assert_eq!((q.wid.as_str(), q.sender.as_str(), q.kind, q.text.as_str()), ("1700000000001", ADA, Kind::Photo, "Look"));
    // To what the owner wrote: nobody's name
    let quote = data_message::Quote { id: Some(5), author_aci: Some(ME[2..].into()), text: Some("Mine".into()), ..Default::default() };
    assert_eq!(heard(DataMessage { quote: Some(quote), ..text("Yes") })[0].quote.as_ref().expect("an answer").sender, "");
}

#[test]
fn long_words_are_split_between_letters() {
    assert_eq!(tell::split("short"), ("short".into(), None));
    let long = "ä".repeat(1500);
    let (first, all) = tell::split(&long);
    assert_eq!((first.len(), all.as_deref()), (2000, Some(long.as_str())));
    let (first, _) = tell::split(&format!("a{long}"));
    assert_eq!(first.len(), 1999);
}

fn sealed(key: &[u8; 64], open: &[u8]) -> (Vec<u8>, Vec<u8>) {
    let begin = [7; 16];
    let mut all = begin.to_vec();
    all.extend(cbc::Encryptor::<aes::Aes256>::new_from_slices(&key[..32], &begin).expect("the sizes").encrypt_padded_vec::<Pkcs7>(open));
    let mut mac = <Hmac<Sha256> as KeyInit>::new_from_slice(&key[32..]).expect("any length");
    mac.update(&all);
    all.extend(mac.finalize().into_bytes());
    let digest = Sha256::digest(&all).to_vec();
    (all, digest)
}

#[test]
fn files_are_opened_as_they_come() {
    let key: [u8; 64] = std::array::from_fn(|i| i as u8);
    for size in [0, 1, 15, 16, 17, 1000, 4096] {
        let open: Vec<u8> = (0..size).map(|i| (i * 7) as u8).collect();
        let mut longer = open.clone();
        longer.resize(size + 50, 0);
        let (all, digest) = sealed(&key, &longer);
        for step in [1, 16, 31, 5000] {
            let (mut o, mut out) = (Opener::new(key, size as u64), vec![]);
            for piece in all.chunks(step) { o.more(piece, &mut out).expect("room"); }
            o.end(&digest, &mut out).unwrap_or_else(|e| panic!("{size} by {step}: {e:?}"));
            assert!(out == open, "{size} by {step}");
        }
    }
    // Touched, cut short, or another one
    let (all, digest) = sealed(&key, &[1; 100]);
    let tried = |bytes: &[u8], digest: &[u8], size| { let (mut o, mut out) = (Opener::new(key, size), vec![]); o.more(bytes, &mut out).and(Ok(())).expect("room"); o.end(digest, &mut out) };
    assert!(tried(&all, &digest, 100).is_ok());
    let mut touched = all.clone();
    touched[40] ^= 1;
    assert!(matches!(tried(&touched, &Sha256::digest(&touched), 100), Err(Wrong::Sealed)));
    assert!(matches!(tried(&all[..90], &digest, 100), Err(Wrong::Sealed)));
    assert!(matches!(tried(&all, &[0; 32], 100), Err(Wrong::Sealed)));
    assert!(matches!(tried(&all, &digest, 300), Err(Wrong::Sealed)));
    assert!(matches!(tried(&[], &digest, 0), Err(Wrong::Sealed)));
}

#[test]
fn keys_and_names() {
    assert_eq!(super::whom(ADA).map(|w| super::key(&w)).as_deref(), Some(ADA));
    let pni = ADA.replacen("s:", "s:PNI:", 1);
    assert_eq!(super::whom(&pni).map(|w| super::key(&w)), Some(pni));
    assert!(super::whom("g:00").is_none() && super::whom("s:nobody").is_none());
    assert_eq!(super::master(&format!("g:{}", "ab".repeat(32))), Some([0xab; 32]));
    assert!(super::master("g:abcd").is_none());
    assert_eq!((super::time("1700000000123/2"), super::time("x")), (1700000000123, 0));
    assert_eq!(super::join::bare("signalcaptcha://signal-hcaptcha.x.y"), "signal-hcaptcha.x.y");
}
