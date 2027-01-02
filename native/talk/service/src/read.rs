// What both networks need to turn a message into what the screens show.
use crate::number;

pub const SMALL: (i64, i64) = (168, 126); // TALK_SMALL_W and TALK_SMALL_H
const TEXT: usize = 64 * 1024;
const QUOTE: usize = 200;

/// Fits the small picture's place and keeps its shape. Small ones stay as they are.
pub fn fit(width: i64, height: i64) -> (i64, i64) {
    if width <= 0 || height <= 0 { return (0, 0); }
    let (w, h) = SMALL;
    if width <= w && height <= h { return (width, height); }
    if width * h > height * w { (w, (height * w / width).max(8)) } else { ((width * h / height).max(8), h) }
}
/// Stickers are drawn smaller than photos.
pub fn fit_sticker(width: i64, height: i64) -> (i64, i64) {
    let (w, h) = fit(if width > 0 { width } else { 512 }, if height > 0 { height } else { 512 });
    (w * 3 / 4, h * 3 / 4)
}

fn cut(text: &str, most: usize) -> String {
    let mut end = text.len().min(most);
    while !text.is_char_boundary(end) { end -= 1; }
    text[..end].to_string()
}
pub fn words(text: &str) -> String { cut(text.trim_end(), TEXT) }
pub fn quote(text: &str) -> String { text.chars().take(QUOTE).collect() }

/// The first phone number of a visiting card, and whom it is of.
pub fn card(vcard: &str) -> (String, String) {
    let (mut name, mut number) = (String::new(), String::new());
    for line in vcard.lines().map(|l| l.trim_end_matches('\r')) {
        let Some((key, value)) = line.split_once(':') else { continue };
        let key = key.rsplit('.').next().unwrap_or(key).to_ascii_uppercase();
        if key == "FN" && name.is_empty() { name = value.trim().replace("\\,", ","); }
        if (key == "TEL" || key.starts_with("TEL;")) && number.is_empty() { number = number::plain(value); }
    }
    (name, number)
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
    pub const PHOTO: &str = "photo";
    pub const PINNED: &str = "pinned";
    pub const CLOSED: &str = "closed";
    pub const OPENED: &str = "opened";
    pub const VANISH: &str = "vanish";
    /// Somebody has a new phone, so the safety number is another one.
    pub const SAFETY: &str = "safety";

    /// In words of the network's own
    pub const SAYS: &str = "says";
    pub const OTHER: &str = "other";

    pub fn of(what: &str, whom: &[String]) -> String { std::iter::once(what).chain(whom.iter().map(String::as_str)).collect::<Vec<_>>().join("\n") }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn pictures_keep_their_shape() {
        assert_eq!((fit(3000, 4000), fit(4000, 10), fit(0, 10), fit(50, 40)), ((94, 126), (168, 8), (0, 0), (50, 40)));
        assert_eq!(fit_sticker(0, 0), (94, 94));
    }

    #[test]
    fn cards() {
        let v = "BEGIN:VCARD\r\nVERSION:3.0\r\nN:Morgan;Alex;;;\r\nFN:Alex Morgan\r\nitem1.TEL;type=CELL:+44 7700 900142\r\nEND:VCARD";
        assert_eq!(card(v), ("Alex Morgan".into(), "+447700900142".into()));
        assert_eq!(card("FN:X\nTEL;type=CELL:07700 900-123").1, "07700900123");
        assert_eq!(card("nonsense"), (String::new(), String::new()));
    }

    #[test]
    fn very_long_words_are_cut_between_letters() { assert!(words(&"é".repeat(TEXT)).len() <= TEXT); }
}
