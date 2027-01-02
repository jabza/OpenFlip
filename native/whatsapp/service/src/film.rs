// Where each picture of an MP4 film is, when it has its turn, which ones a player
// can start at, and how the camera was held. Everything comes from a stranger, so
// every number is checked against the file.
use std::collections::HashMap;
use std::fs::File;
use std::os::unix::fs::FileExt;
use std::path::Path;

pub struct Sample { pub at: u64, pub size: u32, pub when: i64, pub key: bool } // Microseconds
pub struct Film {
    file: File,
    pub samples: Vec<Sample>, // in the order in which the chip wants them
    pub width: usize, pub height: usize,
    pub turn: usize,          // Quarters to the right, for the picture to stand upright
    pub length: i64,          // Milliseconds
    pub annex: Annex,
}

const TABLES: u64 = 32 << 20;
const SAMPLES: usize = 400_000; // Almost four hours

type Boxes<'a> = HashMap<[u8; 4], &'a [u8]>;
fn four(b: &[u8], at: usize) -> Option<u32> { Some(u32::from_be_bytes(b.get(at..at + 4)?.try_into().ok()?)) }
fn eight(b: &[u8], at: usize) -> Option<u64> { Some(u64::from_be_bytes(b.get(at..at + 8)?.try_into().ok()?)) }

fn parts(b: &[u8]) -> Vec<([u8; 4], &[u8])> {
    let (mut list, mut at) = (vec![], 0);
    while let (Some(size), Some(name)) = (four(b, at), b.get(at + 4..at + 8)) {
        let (head, size) = match size { 1 => (16, eight(b, at + 8).unwrap_or(0)), 0 => (8, (b.len() - at) as u64), n => (8, n.into()) };
        let Some(body) = usize::try_from(size).ok().and_then(|s| at.checked_add(s)).filter(|&end| end >= at + head).and_then(|end| b.get(at + head..end)) else { break };
        list.push((name.try_into().unwrap(), body));
        at += size as usize;
    }
    list
}
fn boxes(b: &[u8]) -> Boxes<'_> { parts(b).into_iter().rev().collect() }

impl Film {
    pub fn open(path: &Path) -> Option<Film> {
        let file = File::open(path).ok()?;
        let end = file.metadata().ok()?.len();
        let (mut at, mut head) = (0u64, [0u8; 16]);
        // The index can be before or after the pictures.
        let moov = loop {
            file.read_exact_at(&mut head[..8], at).ok()?;
            let mut size = four(&head, 0)? as u64;
            let mut skip = 8;
            if size == 1 { file.read_exact_at(&mut head[8..], at + 8).ok()?; size = eight(&head, 8)?; skip = 16; }
            if size == 0 { size = end - at; }
            if size < skip || at.checked_add(size)? > end { return None; }
            if &head[4..8] == b"moov" {
                if size > TABLES { return None; }
                let mut b = vec![0; (size - skip) as usize];
                file.read_exact_at(&mut b, at + skip).ok()?;
                break b;
            }
            at += size;
        };
        parts(&moov).into_iter().filter(|p| &p.0 == b"trak").find_map(|p| Self::track(p.1, &moov, end)).map(|(samples, width, height, turn, annex)| {
            let length = samples.iter().map(|s| s.when).max().unwrap_or(0) / 1000 + 33;
            Film { file, samples, width, height, turn, length, annex }
        })
    }

    fn track(trak: &[u8], moov: &[u8], end: u64) -> Option<(Vec<Sample>, usize, usize, usize, Annex)> {
        let t = boxes(trak);
        let mdia = boxes(t.get(b"mdia")?);
        if mdia.get(b"hdlr")?.get(8..12)? != b"vide" { return None; }
        let mdhd = mdia.get(b"mdhd")?;
        let scale = four(mdhd, if mdhd.first()? == &1 { 20 } else { 12 })? as i64;
        if scale == 0 { return None; }
        let minf = boxes(mdia.get(b"minf")?);
        let stbl = boxes(minf.get(b"stbl")?);

        let stsd = parts(stbl.get(b"stsd")?.get(8..)?);
        let (_, entry) = stsd.iter().find(|e| &e.0 == b"avc1" || &e.0 == b"avc3")?;
        let two = |at: usize| entry.get(at..at + 2).map(|b| u16::from_be_bytes([b[0], b[1]]) as usize);
        let (width, height) = (two(24)?, two(26)?);
        let annex = Annex::new(boxes(entry.get(78..)?).get(b"avcC")?)?;

        let tkhd = t.get(b"tkhd")?;
        let m = if tkhd.first()? == &1 { 52 } else { 40 };
        let sign = |at: usize| four(tkhd, at).map(|v| (v as i32).signum());
        let turn = match (sign(m)?, sign(m + 4)?, sign(m + 12)?, sign(m + 16)?) { (0, 1, -1, 0) => 1, (-1, 0, 0, -1) => 2, (0, -1, 1, 0) => 3, _ => 0 };

        // How much of the film to leave out at its start, or how long to wait
        let mut shift = 0i64;
        if let Some(elst) = t.get(b"edts").and_then(|e| boxes(e).get(b"elst").copied()) {
            let whole = boxes(moov).get(b"mvhd").and_then(|h| four(h, if h.first() == Some(&1) { 20 } else { 12 })).filter(|s| *s > 0)? as i64;
            let long = elst.first()? == &1;
            let mut at = 8;
            for _ in 0..four(elst, 4)?.min(16) {
                let (length, from) = if long { (eight(elst, at)? as i64, eight(elst, at + 8)? as i64) } else { (four(elst, at)? as i64, four(elst, at + 4)? as i32 as i64) };
                if from >= 0 { shift -= from.checked_mul(1_000_000)? / scale; break; }
                shift += length.checked_mul(1_000_000)? / whole;
                at += if long { 20 } else { 12 };
            }
        }

        let sizes = stbl.get(b"stsz")?;
        let (same, count) = (four(sizes, 4)?, four(sizes, 8)? as usize);
        if count == 0 || count > SAMPLES || (same == 0 && sizes.len() < 12 + count * 4) { return None; }
        let size = |i: usize| if same > 0 { same } else { four(sizes, 12 + i * 4).unwrap_or(0) };
        let (chunks, wide) = match stbl.get(b"stco") { Some(c) => (c, false), None => (stbl.get(b"co64")?, true) };
        let chunk = |i: usize| if wide { eight(chunks, 8 + i * 8) } else { four(chunks, 8 + i * 4).map(u64::from) };
        let runs = stbl.get(b"stsc")?;
        let run = |i: usize| Some((four(runs, 8 + i * 12)? as usize, four(runs, 12 + i * 12)? as usize));
        let mut samples: Vec<Sample> = Vec::with_capacity(count);
        let (mut r, mut c, many) = (0, 1, four(chunks, 4)? as usize);
        'all: while c <= many {
            while run(r + 1).is_some_and(|n| n.0 <= c && r + 1 < four(runs, 4).unwrap_or(0) as usize) { r += 1; }
            let mut at = chunk(c - 1)?;
            for _ in 0..run(r)?.1 {
                let n = size(samples.len());
                if at.checked_add(n.into())? > end { return None; }
                samples.push(Sample { at, size: n, when: 0, key: false });
                at += n as u64;
                if samples.len() == count { break 'all; }
            }
            c += 1;
        }
        if samples.is_empty() { return None; }

        let times = stbl.get(b"stts")?;
        let (mut i, mut now) = (0, 0i64);
        for e in 0..four(times, 4)? as usize {
            let (n, step) = (four(times, 8 + e * 8)?, four(times, 12 + e * 8)? as i64);
            for _ in 0..n { let Some(s) = samples.get_mut(i) else { break }; s.when = now; now += step; i += 1; }
        }
        // Pictures that lean on a later one are shown in another order than they come.
        if let Some(late) = stbl.get(b"ctts") {
            let mut i = 0;
            for e in 0..four(late, 4)? as usize {
                let (n, by) = (four(late, 8 + e * 8)?, four(late, 12 + e * 8)? as i32 as i64);
                for _ in 0..n { let Some(s) = samples.get_mut(i) else { break }; s.when += by; i += 1; }
            }
        }
        for s in &mut samples { s.when = s.when.checked_mul(1_000_000)? / scale + shift; }
        match stbl.get(b"stss") {
            Some(keys) => for e in 0..four(keys, 4)? as usize { if let Some(s) = four(keys, 8 + e * 4).and_then(|n| samples.get_mut((n as usize).checked_sub(1)?)) { s.key = true; } },
            None => for s in &mut samples { s.key = true; },
        }
        samples[0].key = true;
        Some((samples, width, height, turn, annex))
    }

    pub fn read(&self, i: usize, out: &mut Vec<u8>) -> bool {
        out.resize(self.samples[i].size as usize, 0);
        self.file.read_exact_at(out, self.samples[i].at).is_ok()
    }
    /// The last picture to start at before this moment in milliseconds
    pub fn start_for(&self, ms: i64) -> usize { self.samples.iter().rposition(|s| s.key && s.when <= ms * 1000 + 1000).unwrap_or(0) }
}

/// MP4 keeps the length before each part of a picture, and the chip wants a mark
/// there instead. It also wants the settings again before each key picture.
pub struct Annex { length: usize, head: Vec<u8> }
impl Annex {
    fn new(avcc: &[u8]) -> Option<Annex> {
        let length = (*avcc.get(4)? & 3) as usize + 1;
        let (mut head, mut at) = (vec![], 5);
        for mask in [0x1f, 0xff] {
            let n = avcc.get(at)? & mask;
            at += 1;
            for _ in 0..n {
                let size = u16::from_be_bytes([*avcc.get(at)?, *avcc.get(at + 1)?]) as usize;
                head.extend([0, 0, 0, 1]);
                head.extend(avcc.get(at + 2..at + 2 + size)?);
                at += 2 + size;
            }
        }
        Some(Annex { length, head })
    }
    pub fn write(&self, sample: &[u8], key: bool, out: &mut Vec<u8>) {
        out.clear();
        if key { out.extend(&self.head); }
        let mut at = 0;
        while at + self.length < sample.len() {
            let size = sample[at..at + self.length].iter().fold(0usize, |n, b| n << 8 | *b as usize);
            at += self.length;
            let Some(part) = at.checked_add(size).and_then(|end| sample.get(at..end)) else { return };
            at += size;
            out.extend([0, 0, 0, 1]);
            out.extend(part);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::play::tests::made;
    use std::process::Command;

    const TEST: [&str; 4] = ["-f", "lavfi", "-i", "testsrc=size=320x180:rate=25:duration=3"];
    const H264: [&str; 8] = ["-c:v", "libx264", "-pix_fmt", "yuv420p", "-g", "25", "-bf", "2"];

    #[test]
    fn finds_every_picture() {
        let path = made("index.mp4", &[&TEST[..], &H264].concat());
        let f = Film::open(&path).unwrap();
        assert_eq!((f.width, f.height, f.turn, f.samples.len()), (320, 180, 0, 75));
        // The same that ffmpeg finds, in the same order
        let out = Command::new("ffprobe").args(["-v", "error", "-show_entries", "packet=pts_time,pos,size,flags", "-of", "csv=p=0"]).arg(&path).output().unwrap();
        for (line, s) in String::from_utf8(out.stdout).unwrap().lines().zip(&f.samples) {
            let l: Vec<&str> = line.split(',').collect();
            let when = (l[0].parse::<f64>().unwrap() * 1e6) as i64;
            assert!((when - s.when).abs() < 10 && l[1] == s.size.to_string() && l[2] == s.at.to_string() && l[3].starts_with('K') == s.key, "{line}: {} {} {} {}", s.when, s.size, s.at, s.key);
        }
        assert_eq!((f.start_for(0), f.samples[f.start_for(2100)].when / 1000), (0, 2000));
        // What goes to the chip is a film by itself.
        let (mut all, mut sample, mut out) = (vec![], vec![], vec![]);
        for i in f.start_for(1100)..75 { assert!(f.read(i, &mut sample)); f.annex.write(&sample, f.samples[i].key, &mut out); all.extend(&out); }
        let raw = path.with_extension("h264");
        std::fs::write(&raw, &all).unwrap();
        let out = Command::new("ffprobe").args(["-v", "error", "-count_frames", "-show_entries", "stream=nb_read_frames", "-of", "csv=p=0"]).arg(&raw).output().unwrap();
        assert_eq!((String::from_utf8_lossy(&out.stdout).trim(), out.stderr.len()), ("50", 0));
        for p in [path, raw] { std::fs::remove_file(p).unwrap(); }
    }

    #[test]
    fn held_upright_and_broken_ones() {
        let flat = made("flat.mp4", &[&TEST[..], &H264].concat());
        let path = made("held.mp4", &["-display_rotation", "-90", "-i", flat.to_str().unwrap(), "-c", "copy"]);
        assert_eq!(Film::open(&path).unwrap().turn, 1);
        let good = std::fs::read(&path).unwrap();
        let moov = good.windows(4).position(|w| w == b"moov").unwrap();
        let (mut sample, mut out) = (vec![], vec![]);
        for i in (moov + 4..good.len()).step_by(3) {
            let mut bad = good.clone();
            bad[i] ^= 0x81;
            std::fs::write(&path, &bad).unwrap();
            if let Some(f) = Film::open(&path) { let k = f.start_for(1500); if f.samples[k].size < 1 << 20 && f.read(k, &mut sample) { f.annex.write(&sample, true, &mut out); } }
        }
        std::fs::write(&path, &good[..good.len() / 2]).unwrap();
        assert!(Film::open(&path).is_none());
        for p in [path, flat] { std::fs::remove_file(p).unwrap(); }
    }
}
