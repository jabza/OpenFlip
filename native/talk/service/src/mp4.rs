//! Writes MP4: a film with sound, or a voice message. What was recorded comes first
//! into a file of its own. At the end the index goes before it, so that the others
//! can play it while it still loads.
use std::ffi::c_int;
use std::fs::File;
use std::io::{BufWriter, Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};

pub const RATE: u32 = 48000;
pub const PIECE: usize = 1024; // Frames of sound in a packet

enum Pictures {}
enum Sound {}
unsafe extern "C" {
    fn make_pictures(width: c_int, height: c_int) -> *mut Pictures;
    fn make_pictures_head(p: *mut Pictures, out: *mut u8, room: c_int) -> c_int;
    fn make_picture(p: *mut Pictures, rgb565: *const u16, out: *mut *const u8, key: *mut bool) -> c_int;
    fn make_pictures_end(p: *mut Pictures);
    fn make_sound(bits: c_int) -> *mut Sound;
    fn make_sound_pack(s: *mut Sound, frames: *const i16, out: *mut u8, room: c_int) -> c_int;
    fn make_sound_end(s: *mut Sound);
}

struct Sample { at: u64, size: u32, when: u32, key: bool }

pub struct Maker {
    path: PathBuf, rough: PathBuf, file: BufWriter<File>, at: u64,
    pictures: *mut Pictures, size: (usize, usize), sets: Vec<u8>, seen: Vec<Sample>,
    sound: *mut Sound, heard: Vec<Sample>, held: Vec<i16>,
}
unsafe impl Send for Maker {}

impl Maker {
    /// With pictures of this size, or none. The bits are those of its sound in a second.
    pub fn new(path: &Path, size: Option<(usize, usize)>, bits: i32) -> Option<Maker> {
        let rough = path.with_extension("rough");
        let file = BufWriter::new(File::create(&rough).map_err(|e| log::error!("{e}")).ok()?);
        let (w, h) = size.unwrap_or_default();
        let pictures = if size.is_some() { unsafe { make_pictures(w as c_int, h as c_int) } } else { std::ptr::null_mut() };
        let mut m = Maker { path: path.into(), rough, file, at: 0, pictures, size: (w, h), sets: vec![0; 512], seen: vec![], sound: unsafe { make_sound(bits) }, heard: vec![], held: vec![] };
        if m.sound.is_null() || size.is_some() && m.pictures.is_null() { log::error!("An encoder doesn't work"); return None; }
        let n = if pictures.is_null() { 0 } else { unsafe { make_pictures_head(pictures, m.sets.as_mut_ptr(), m.sets.len() as c_int) } };
        m.sets.truncate(n.max(0) as usize);
        Some(m)
    }

    fn keep(&mut self, data: &[u8]) -> Option<u64> {
        let at = self.at;
        self.file.write_all(data).ok()?;
        self.at += data.len() as u64;
        Some(at)
    }
    pub fn picture(&mut self, rgb565: &[u16], ms: u32) -> bool {
        assert_eq!(rgb565.len(), self.size.0 * self.size.1);
        if self.seen.last().is_some_and(|s| s.when >= ms) { return true; }
        let (mut out, mut key) = (std::ptr::null(), false);
        let n = unsafe { make_picture(self.pictures, rgb565.as_ptr(), &mut out, &mut key) };
        if n <= 0 { return n == 0; }
        let Some(at) = self.keep(unsafe { std::slice::from_raw_parts(out, n as usize) }) else { return false };
        self.seen.push(Sample { at, size: n as u32, when: ms, key });
        true
    }
    pub fn sound(&mut self, frames: &[i16]) -> bool {
        self.held.extend(frames);
        let mut from = 0;
        let mut fine = true;
        while fine && self.held.len() - from >= PIECE {
            let mut out = [0u8; 2048];
            let n = unsafe { make_sound_pack(self.sound, self.held[from..].as_ptr(), out.as_mut_ptr(), out.len() as c_int) };
            from += PIECE;
            fine = n >= 0;
            if n > 0 {
                let Some(at) = self.keep(&out[..n as usize]) else { return false };
                self.heard.push(Sample { at, size: n as u32, when: (self.heard.len() * PIECE) as u32, key: true });
            }
        }
        self.held.drain(..from);
        fine
    }

    /// Its length in milliseconds
    pub fn end(mut self) -> Option<i64> {
        if !self.held.is_empty() { let rest = vec![0; PIECE - self.held.len()]; self.sound(&rest); }
        if self.seen.is_empty() && self.heard.is_empty() { return None; }
        let shown = self.seen.last().map_or(0, |s| s.when + if self.seen.len() > 1 { s.when / (self.seen.len() as u32 - 1) } else { 66 });
        let played = (self.heard.len() * PIECE) as u64 * 1000 / RATE as u64;
        let ms = (shown as u64).max(played) as u32;
        let head = b"\x00\x00\x00\x1cftypisom\x00\x00\x02\x00isomiso2mp41".to_vec();
        let mut tracks = vec![];
        if !self.seen.is_empty() {
            tracks.push(Track { kind: Kind::Pictures(self.size.0 as u16, self.size.1 as u16), entry: seen_entry(self.size, &self.sets)?, scale: 1000, end: shown, samples: &self.seen });
        }
        if !self.heard.is_empty() { tracks.push(Track { kind: Kind::Sound, entry: heard_entry(), scale: RATE, end: (self.heard.len() * PIECE) as u32, samples: &self.heard }); }
        // The index is as long with other numbers in it.
        let shift = (head.len() + index(&tracks, ms, 0).len() + 8) as u64;
        let index = index(&tracks, ms, shift);
        drop(tracks);
        self.file.flush().ok()?;
        let mut from = File::open(&self.rough).ok()?;
        from.seek(SeekFrom::Start(0)).ok()?;
        let mut to = File::create(&self.path).ok()?;
        to.write_all(&head).ok()?;
        to.write_all(&index).ok()?;
        to.write_all(&u32::try_from(self.at + 8).ok()?.to_be_bytes()).ok()?;
        to.write_all(b"mdat").ok()?;
        (std::io::copy(&mut from.take(self.at), &mut to).ok()? == self.at).then_some(ms.into())
    }
}
impl Drop for Maker {
    fn drop(&mut self) {
        unsafe { make_pictures_end(self.pictures); make_sound_end(self.sound); }
        let _ = std::fs::remove_file(&self.rough);
    }
}

// --- the index, see ISO/IEC 14496-12 ---

enum Kind { Pictures(u16, u16), Sound }
struct Track<'a> { kind: Kind, entry: Vec<u8>, scale: u32, end: u32, samples: &'a [Sample] }

fn part(name: &[u8; 4], body: &[&[u8]]) -> Vec<u8> {
    let size = 8 + body.iter().map(|b| b.len()).sum::<usize>();
    let mut out = Vec::with_capacity(size);
    out.extend((size as u32).to_be_bytes());
    out.extend(name);
    for b in body { out.extend(*b); }
    out
}
fn all(numbers: impl IntoIterator<Item = u32>) -> Vec<u8> { numbers.into_iter().flat_map(u32::to_be_bytes).collect() }
fn halves(numbers: &[u16]) -> Vec<u8> { numbers.iter().flat_map(|n| n.to_be_bytes()).collect() }
const UPRIGHT: [u32; 9] = [0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000];

fn index(tracks: &[Track], ms: u32, shift: u64) -> Vec<u8> {
    let mut list = vec![part(b"mvhd", &[&all([0, 0, 0, 1000, ms, 0x10000, 0x01000000, 0, 0]), &all(UPRIGHT), &all([0, 0, 0, 0, 0, 0, tracks.len() as u32 + 1])])];
    for (i, t) in tracks.iter().enumerate() {
        let (loud, w, h) = match t.kind { Kind::Pictures(w, h) => (0, w, h), Kind::Sound => (0x01000000, 0, 0) };
        let long = (t.end as u64 * 1000 / t.scale as u64) as u32;
        let head = part(b"tkhd", &[&all([3, 0, 0, i as u32 + 1, 0, long, 0, 0, 0, loud]), &all(UPRIGHT), &all([(w as u32) << 16, (h as u32) << 16])]);
        let (sort, media): (&[u8; 4], _) = match t.kind { Kind::Pictures(..) => (b"vide", part(b"vmhd", &[&all([1, 0, 0])])), Kind::Sound => (b"soun", part(b"smhd", &[&all([0, 0])])) };
        let n = t.samples.len() as u32;
        // How long each one lasts, and how many of the same length follow each other
        let mut lasts: Vec<(u32, u32)> = vec![];
        for (i, s) in t.samples.iter().enumerate() {
            let long = t.samples.get(i + 1).map_or(t.end, |next| next.when) - s.when;
            match lasts.last_mut() { Some(l) if l.1 == long => l.0 += 1, _ => lasts.push((1, long)) }
        }
        let mut table = vec![
            part(b"stsd", &[&all([0, 1]), &t.entry]),
            part(b"stts", &[&all([0, lasts.len() as u32]), &all(lasts.into_iter().flat_map(|l| [l.0, l.1]))]),
            part(b"stsc", &[&all([0, 1, 1, 1, 1])]),
            part(b"stsz", &[&all([0, 0, n]), &all(t.samples.iter().map(|s| s.size))]),
            part(b"stco", &[&all([0, n]), &all(t.samples.iter().map(|s| (s.at + shift) as u32))]),
        ];
        if let Kind::Pictures(..) = t.kind {
            let keys: Vec<u32> = t.samples.iter().enumerate().filter(|s| s.1.key).map(|s| s.0 as u32 + 1).collect();
            table.push(part(b"stss", &[&all([0, keys.len() as u32]), &all(keys)]));
        }
        let info = part(b"minf", &[&media, &part(b"dinf", &[&part(b"dref", &[&all([0, 1]), &part(b"url ", &[&all([1])])])]), &part(b"stbl", &[&table.concat()])]);
        let media = part(b"mdia", &[&part(b"mdhd", &[&all([0, 0, 0, t.scale, t.end, 0x55c40000])]), &part(b"hdlr", &[&all([0, 0]), sort, &all([0, 0, 0]), b"OpenFlip\0"]), &info]);
        list.push(part(b"trak", &[&head, &media]));
    }
    part(b"moov", &[&list.concat()])
}

fn seen_entry((w, h): (usize, usize), sets: &[u8]) -> Option<Vec<u8>> {
    let (mut sps, mut pps, mut at) = (None, None, 0);
    while let Some(size) = sets.get(at..at + 4) {
        let size = u32::from_be_bytes(size.try_into().ok()?) as usize;
        let one = sets.get(at + 4..at + 4 + size)?;
        match one.first()? & 31 { 7 => sps = Some(one), 8 => pps = Some(one), _ => {} }
        at += 4 + size;
    }
    let (sps, pps) = (sps?, pps?);
    let how = part(b"avcC", &[&[1, *sps.get(1)?, *sps.get(2)?, *sps.get(3)?, 0xff, 0xe1], &(sps.len() as u16).to_be_bytes(), sps, &[1], &(pps.len() as u16).to_be_bytes(), pps]);
    Some(part(b"avc1", &[&halves(&[0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, w as u16, h as u16, 72, 0, 72, 0, 0, 0, 1]), &[0; 32], &halves(&[24, 0xffff]), &how]))
}
fn heard_entry() -> Vec<u8> {
    // AAC-LC, 48 kHz, one channel
    let how = [&[0, 0, 0, 0, 3, 25, 0, 0, 0, 4, 17, 0x40, 0x15][..], &[0; 11], &[5, 2, 0x11, 0x88, 6, 1, 2]].concat();
    part(b"mp4a", &[&halves(&[0, 0, 0, 1, 0, 0, 0, 0, 1, 16, 0, 0, RATE as u16, 0]), &part(b"esds", &[&how])])
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::process::Command;

    fn look(path: &Path, what: &str) -> String {
        String::from_utf8(Command::new("ffprobe").args(["-v", "error", "-of", "csv=p=0", "-count_packets", "-show_entries", what]).arg(path).output().unwrap().stdout).unwrap()
    }

    #[test]
    fn films_that_others_can_play() {
        let path = std::env::temp_dir().join(format!("openflip-made-{}.mp4", std::process::id()));
        let mut m = Maker::new(&path, Some((240, 320)), 64000).unwrap();
        let mut view = vec![0u16; 240 * 320];
        for i in 0..30u32 {
            for (y, row) in view.chunks_exact_mut(240).enumerate() { row.fill(if y / 20 == i as usize % 16 { 0xffff } else if y < 160 { 0xf800 } else { 0x001f }); }
            assert!(m.picture(&view, i * 66 + i % 3));
            let tone: Vec<i16> = (0..3200).map(|n| (9000.0 * ((i * 3200 + n) as f32 * 440.0 * std::f32::consts::TAU / 48000.0).sin()) as i16).collect();
            assert!(m.sound(&tone));
        }
        let ms = m.end().unwrap();
        assert!((1960..2060).contains(&ms), "{ms}");
        assert!(!path.with_extension("rough").exists());
        assert_eq!(look(&path, "stream=codec_name,profile,width,height,nb_read_packets").split_whitespace().collect::<Vec<_>>(), ["h264,Main,240,320,30", "aac,LC,94"]);
        // All of it can be decoded without a word from ffmpeg, and is what went in.
        let out = Command::new("ffmpeg").args(["-v", "warning", "-i"]).arg(&path).args(["-f", "rawvideo", "-pix_fmt", "rgb24", "-frames:v", "1", "-", "-map", "0:a", "-f", "null", "/dev/null"]).output().unwrap();
        assert_eq!(String::from_utf8_lossy(&out.stderr), "");
        let at = |x: usize, y: usize| &out.stdout[(y * 240 + x) * 3..][..3];
        assert!(at(120, 100)[0] > 240 && at(120, 100)[2] < 15 && at(120, 250)[2] > 240 && at(120, 250)[0] < 15 && at(120, 8).iter().all(|c| *c > 240), "{:?} {:?} {:?}", at(120, 100), at(120, 250), at(120, 8));
        assert_eq!(crate::play::measure(&path).map(|m| (m.0, m.1)), Some((240, 320)));
        std::fs::remove_file(path).unwrap();
    }

    #[test]
    fn a_voice_message() {
        let path = std::env::temp_dir().join(format!("openflip-spoken-{}.m4a", std::process::id()));
        let mut m = Maker::new(&path, None, 48000).unwrap();
        for i in 0..50 { assert!(m.sound(&(0..960).map(|n| (9000.0 * ((i * 960 + n) as f32 * 440.0 * std::f32::consts::TAU / 48000.0).sin()) as i16).collect::<Vec<_>>())); }
        let ms = m.end().unwrap();
        assert!((1000..1030).contains(&ms));
        assert_eq!(look(&path, "stream=codec_name,channels,sample_rate").trim(), "aac,48000,1");
        assert!(Maker::new(&path, None, 48000).unwrap().end().is_none(), "nothing in it");
        std::fs::remove_file(path).unwrap();
    }
}
