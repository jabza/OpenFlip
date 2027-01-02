// Pictures from strangers, made into what the screen takes: RGB565 in the size
// that is asked for. All of it is safe Rust, so a broken one is just no picture.
use crate::read::SMALL;
use std::io::Cursor;

pub const CLEAR: u16 = 0x0821; // TALK_CLEAR
const MOST: u64 = 24_000_000;  // pixels, more than any phone sends
const KEPT: u64 = 3_200_000;   // pixels while one looks at it

/// Three bytes for each pixel, and one more if it has holes.
pub struct Picture { pub w: usize, pub h: usize, pub n: usize, pub data: Vec<u8> }

pub fn read(data: &[u8], want: Option<(u16, u16)>) -> Option<Picture> {
    if data.starts_with(&[0xff, 0xd8]) { jpeg(data, want) } else if data.starts_with(b"RIFF") { webp(data) } else if data.starts_with(b"\x89PNG") { png(data) } else { None }
}

fn jpeg(data: &[u8], want: Option<(u16, u16)>) -> Option<Picture> {
    let mut d = jpeg_decoder::Decoder::new(Cursor::new(data));
    d.read_info().ok()?;
    let i = d.info()?;
    let size = i.width as u64 * i.height as u64;
    if size == 0 || size > MOST { return None; }
    // It can leave out half of the detail, or more, and then it's quick and small.
    let (mut w, mut h) = want.unwrap_or((i.width, i.height));
    if want.is_none() { while w as u64 * h as u64 > KEPT { w = w.div_ceil(2); h = h.div_ceil(2); } }
    d.scale(w, h).ok()?;
    d.set_max_decoding_buffer_size(KEPT as usize * 16);
    let data = d.decode().ok()?;
    let i = d.info()?;
    let (w, h) = (i.width as usize, i.height as usize);
    let data = match i.pixel_format {
        jpeg_decoder::PixelFormat::RGB24 => data,
        jpeg_decoder::PixelFormat::L8 => data.iter().flat_map(|&g| [g; 3]).collect(),
        jpeg_decoder::PixelFormat::L16 => data.chunks_exact(2).flat_map(|g| [g[0]; 3]).collect(),
        // Written by Adobe's programs, with the inks turned round
        jpeg_decoder::PixelFormat::CMYK32 => data.chunks_exact(4).flat_map(|c| [0, 1, 2].map(|k| (c[k] as u32 * c[3] as u32 / 255) as u8)).collect(),
    };
    (data.len() == w * h * 3).then_some(Picture { w, h, n: 3, data })
}

fn webp(data: &[u8]) -> Option<Picture> {
    let mut d = image_webp::WebPDecoder::new(Cursor::new(data)).ok()?;
    let (w, h) = d.dimensions();
    if w as u64 * h as u64 > KEPT * 2 { return None; }
    d.set_memory_limit(64 << 20);
    let n = if d.has_alpha() { 4 } else { 3 };
    let mut out = vec![0; d.output_buffer_size()?];
    // Of a moving one, how it begins
    if d.is_animated() { d.read_frame(&mut out).ok()?; } else { d.read_image(&mut out).ok()?; }
    (out.len() == w as usize * h as usize * n).then_some(Picture { w: w as usize, h: h as usize, n, data: out })
}

fn png(data: &[u8]) -> Option<Picture> {
    let mut d = png::Decoder::new_with_limits(Cursor::new(data), png::Limits { bytes: 64 << 20 });
    d.set_transformations(png::Transformations::normalize_to_color8());
    let mut r = d.read_info().ok()?;
    if r.info().width as u64 * r.info().height as u64 > MOST / 2 { return None; }
    let mut out = vec![0; r.output_buffer_size()?];
    let f = r.next_frame(&mut out).ok()?;
    out.truncate(f.buffer_size());
    let (n, data) = match f.color_type {
        png::ColorType::Rgb => (3, out), png::ColorType::Rgba => (4, out),
        png::ColorType::Grayscale => (3, out.iter().flat_map(|&g| [g; 3]).collect()),
        png::ColorType::GrayscaleAlpha => (4, out.chunks_exact(2).flat_map(|g| [g[0], g[0], g[0], g[1]]).collect()),
        png::ColorType::Indexed => return None,
    };
    Some(Picture { w: f.width as usize, h: f.height as usize, n, data })
}

const LETTERS: &[u8] = b"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz#$%*+,-.:;=?@[]^_{|}~";
fn turn(n: usize, at: usize, all: usize) -> f32 { (std::f32::consts::PI * n as f32 * at as f32 / all as f32).cos() }

/// A few waves of colour in a line of letters, as Signal sends them ahead of a picture.
/// From the description at blurha.sh.
pub fn blurhash(words: &str) -> Option<Picture> {
    let value = |from: usize, n: usize| words.as_bytes().get(from..from + n)?.iter().try_fold(0u32, |v, c| Some(v * 83 + LETTERS.iter().position(|l| l == c)? as u32));
    let size = value(0, 1)?;
    let (across, down) = (size as usize % 9 + 1, size as usize / 9 + 1);
    if words.len() != 4 + 2 * across * down { return None; }
    let most = (value(1, 1)? + 1) as f32 / 166.0;
    let first = value(2, 4)?;
    let mut waves = vec![[light(first >> 16), light(first >> 8 & 255), light(first & 255)]];
    for i in 1..across * down {
        let v = value(4 + i * 2, 2)?;
        waves.push([v / 361, v / 19 % 19, v % 19].map(|q| { let f = (q as f32 - 9.0) / 9.0; f.abs() * f * most }));
    }
    let (w, h) = (32, 24);
    let mut data = Vec::with_capacity(w * h * 3);
    for y in 0..h { for x in 0..w {
        let mut sum = [0f32; 3];
        for (i, wave) in waves.iter().enumerate() {
            let share = turn(i % across, x, w) * turn(i / across, y, h);
            for k in 0..3 { sum[k] += wave[k] * share; }
        }
        data.extend(sum.map(unlight));
    } }
    Some(Picture { w, h, n: 3, data })
}
fn light(v: u32) -> f32 { let v = v as f32 / 255.0; if v <= 0.04045 { v / 12.92 } else { ((v + 0.055) / 1.055).powf(2.4) } }
fn unlight(v: f32) -> u8 { let v = v.clamp(0.0, 1.0); ((if v <= 0.0031308 { v * 12.92 } else { 1.055 * v.powf(1.0 / 2.4) - 0.055 }) * 255.0 + 0.5) as u8 }

impl Picture {
    /// The same letters for one that we send
    pub fn to_blurhash(&self) -> String {
        let (across, down) = if self.w < self.h { (3, 4) } else { (4, 3) };
        let (w, h) = (32, 32);
        let rgb = self.plain(w, h);
        let mut waves = vec![[0f32; 3]; across * down];
        for (i, wave) in waves.iter_mut().enumerate() {
            for (at, p) in rgb.chunks_exact(3).enumerate() {
                let share = turn(i % across, at % w, w) * turn(i / across, at / w, h) * if i == 0 { 1.0 } else { 2.0 } / (w * h) as f32;
                for k in 0..3 { wave[k] += light(p[k].into()) * share; }
            }
        }
        let mut words = String::new();
        let mut put = |v: u32, n: u32| for k in (0..n).rev() { words.push(LETTERS[(v / 83u32.pow(k) % 83) as usize] as char); };
        put(((across - 1) + (down - 1) * 9) as u32, 1);
        let most = waves[1..].iter().flatten().fold(0f32, |m, v| m.max(v.abs()));
        let steps = (most * 166.0 - 0.5).clamp(0.0, 82.0) as u32;
        put(steps, 1);
        let most = (steps + 1) as f32 / 166.0;
        put(waves[0].iter().fold(0, |all, &v| all << 8 | unlight(v) as u32), 4);
        for wave in &waves[1..] {
            put(wave.iter().fold(0, |all, v| { let f = v / most; all * 19 + (f.signum() * f.abs().sqrt() * 9.0 + 9.5).clamp(0.0, 18.0) as u32 }), 2);
        }
        words
    }
}

/// What came inside a message, for the time until its picture is there
pub fn preview(data: &[u8]) -> Option<Picture> {
    match data.strip_prefix(b"blurhash:") { Some(words) => blurhash(std::str::from_utf8(words).ok()?), None => read(data, None) }
}

/// Where the picture goes. Turned, its top is at the right edge of the screen,
/// as films are in the browser.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct View { pub width: usize, pub height: usize, pub zoom: usize, pub x: usize, pub y: usize, pub turned: bool }

impl Picture {
    /// All of it in this size. Each pixel is the mean of those it stands for.
    pub fn small(&self, w: usize, h: usize) -> Vec<u16> { self.part(0.0, 0.0, self.w as f32, self.h as f32, w, h) }

    fn part(&self, left: f32, top: f32, across: f32, down: f32, w: usize, h: usize) -> Vec<u16> {
        let mut out = Vec::with_capacity(w * h);
        // Edges in 1/256 of a pixel, so that it's fine for both larger and smaller.
        let edges = |from: f32, length: f32, n: usize, limit: usize| (0..=n).map(|i| (((from + length * i as f32 / n as f32) * 256.0) as i64).clamp(0, limit as i64 * 256)).collect::<Vec<_>>();
        let (xs, ys) = (edges(left, across, w, self.w), edges(top, down, h, self.h));
        let larger = across < w as f32 || down < h as f32;
        for y in 0..h {
            for x in 0..w {
                let (mut sum, mut all) = ([0u32; 4], 0u32);
                if larger {
                    // Between the four nearest
                    let (cx, cy) = (((xs[x] + xs[x + 1]) / 2 - 128).max(0), ((ys[y] + ys[y + 1]) / 2 - 128).max(0));
                    let (fx, fy) = ((cx % 256) as u32, (cy % 256) as u32);
                    for (dx, dy, share) in [(0, 0, (256 - fx) * (256 - fy)), (1, 0, fx * (256 - fy)), (0, 1, (256 - fx) * fy), (1, 1, fx * fy)] {
                        let p = self.at((cx / 256) as usize + dx, (cy / 256) as usize + dy);
                        for k in 0..self.n { sum[k] += p[k] as u32 * (share >> 8); }
                        all += share >> 8;
                    }
                } else {
                    let (x0, x1) = ((xs[x] / 256) as usize, ((xs[x + 1] + 255) / 256) as usize);
                    let (y0, y1) = ((ys[y] / 256) as usize, ((ys[y + 1] + 255) / 256) as usize);
                    for yy in y0..y1.max(y0 + 1) { for xx in x0..x1.max(x0 + 1) {
                        let p = self.at(xx, yy);
                        for k in 0..self.n { sum[k] += p[k] as u32; }
                        all += 1;
                    } }
                }
                out.push(colour(sum, all.max(1), self.n == 4, x, y));
            }
        }
        out
    }

    fn at(&self, x: usize, y: usize) -> &[u8] { let i = (y.min(self.h - 1) * self.w + x.min(self.w - 1)) * self.n; &self.data[i..i + self.n] }

    /// Centred on black, or a part of it once it's larger than the screen.
    pub fn view(&self, v: &View, out: &mut [u16]) {
        let (sw, sh) = if v.turned { (v.height, v.width) } else { (v.width, v.height) };
        out.fill(0);
        let fits = (sw as f32 / self.w as f32).min(sh as f32 / self.h as f32);
        let scale = fits * v.zoom.max(1) as f32;
        let (w, h) = (((self.w as f32 * scale) as usize).clamp(1, sw), ((self.h as f32 * scale) as usize).clamp(1, sh));
        let (across, down) = ((w as f32 / scale).min(self.w as f32), (h as f32 / scale).min(self.h as f32));
        let part = self.part((self.w as f32 - across) * v.x.min(100) as f32 / 100.0, (self.h as f32 - down) * v.y.min(100) as f32 / 100.0, across, down, w, h);
        let (ox, oy) = ((sw - w) / 2, (sh - h) / 2);
        for y in 0..h { for x in 0..w {
            let (px, py) = (ox + x, oy + y);
            // The holes of a sticker are black here.
            let c = part[y * w + x];
            let c = if c == CLEAR && self.n == 4 { 0 } else { c };
            if v.turned { out[px * v.width + v.width - 1 - py] = c; } else { out[py * v.width + px] = c; }
        } }
    }
}

/// The screen has 32 steps of red. A small pattern hides the steps in a sky.
fn colour(sum: [u32; 4], all: u32, holes: bool, x: usize, y: usize) -> u16 {
    const PATTERN: [[u32; 4]; 4] = [[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]];
    let d = PATTERN[y & 3][x & 3];
    if holes && sum[3] / all < 128 { return CLEAR; }
    let [r, g, b] = [(sum[0], 3), (sum[1], 2), (sum[2], 3)].map(|(s, cut)| (s / all + (d >> (4 - cut))).min(255) >> cut);
    let c = (r << 11 | g << 5 | b) as u16;
    if c == CLEAR { c + 1 } else { c }
}

pub struct Made { pub jpeg: Vec<u8>, pub preview: Vec<u8>, pub w: usize, pub h: usize }

/// A photo of the owner's, in the size that the others get it, and the blurred
/// little one that the others see while it loads.
pub fn to_send(data: &[u8]) -> Option<Made> {
    send(read(data, None)?, upright(data))
}
/// One of the phone's camera, which lies on its side: its left is the upper edge.
pub fn from_camera(rgb: &[u8], w: usize, h: usize) -> Option<Made> { send(Picture { w, h, n: 3, data: rgb.to_vec() }, 6) }

/// The first picture of a film, which the others see until it's loaded
pub fn of_film(rgb565: &[u16], w: usize, h: usize) -> Vec<u8> {
    let rgb: Vec<u8> = rgb565.iter().flat_map(|&c| { let c = c as u32; [(c >> 11) * 255 / 31, (c >> 5 & 63) * 255 / 63, (c & 31) * 255 / 31].map(|v| v as u8) }).collect();
    let mut out = vec![];
    let _ = jpeg_encoder::Encoder::new(&mut out, 70).encode(&rgb, w as u16, h as u16, jpeg_encoder::ColorType::Rgb);
    out
}
pub const OF_FILM: usize = 320; // Telegram takes no larger ones.

fn send(whole: Picture, turn: u16) -> Option<Made> {
    let fit = |most: usize| { let f = (most as f32 / whole.w.max(whole.h) as f32).min(1.0); (((whole.w as f32 * f) as usize).max(1), ((whole.h as f32 * f) as usize).max(1)) };
    let make = |most: usize, quality: u8| {
        let (w, h) = fit(most);
        let rgb = whole.plain(w, h);
        let (rgb, w, h) = turned(rgb, w, h, turn);
        let mut out = vec![];
        jpeg_encoder::Encoder::new(&mut out, quality).encode(&rgb, w as u16, h as u16, jpeg_encoder::ColorType::Rgb).ok()?;
        Some((out, w, h))
    };
    let (jpeg, w, h) = make(1600, 80)?;
    let (preview, _, _) = make(96, 50)?;
    Some(Made { jpeg, preview, w, h })
}

impl Picture {
    fn plain(&self, w: usize, h: usize) -> Vec<u8> {
        let mut out = Vec::with_capacity(w * h * 3);
        for y in 0..h {
            let (y0, y1) = (y * self.h / h, ((y + 1) * self.h / h).max(y * self.h / h + 1));
            for x in 0..w {
                let (x0, x1) = (x * self.w / w, ((x + 1) * self.w / w).max(x * self.w / w + 1));
                let mut sum = [0u32; 3];
                for yy in y0..y1 { for xx in x0..x1 { let p = self.at(xx, yy); for k in 0..3 { sum[k] += p[k] as u32; } } }
                let all = ((y1 - y0) * (x1 - x0)) as u32;
                out.extend(sum.map(|s| (s / all) as u8));
            }
        }
        out
    }
}

/// How a camera was held, from the Exif part: 1, 3, 6 or 8.
fn upright(data: &[u8]) -> u16 {
    let find = || -> Option<u16> {
        let mut at = 2;
        while data.get(at)? == &0xff {
            let (kind, length) = (*data.get(at + 1)?, u16::from_be_bytes([*data.get(at + 2)?, *data.get(at + 3)?]) as usize);
            if kind == 0xe1 && data.get(at + 4..at + 10)? == b"Exif\0\0" {
                let t = data.get(at + 10..at + 2 + length)?;
                let little = t.starts_with(b"II");
                let two = |o: usize| t.get(o..o + 2).map(|b| if little { u16::from_le_bytes([b[0], b[1]]) } else { u16::from_be_bytes([b[0], b[1]]) });
                let four = |o: usize| Some(if little { two(o)? as usize | (two(o + 2)? as usize) << 16 } else { (two(o)? as usize) << 16 | two(o + 2)? as usize });
                let list = four(4)?;
                for i in 0..two(list)? as usize { if two(list + 2 + i * 12)? == 0x112 { return two(list + 10 + i * 12); } }
                return None;
            }
            if kind == 0xda { return None; }
            at += 2 + length;
        }
        None
    };
    find().unwrap_or(1)
}

fn turned(rgb: Vec<u8>, w: usize, h: usize, how: u16) -> (Vec<u8>, usize, usize) {
    let (nw, nh) = if matches!(how, 6 | 8) { (h, w) } else { (w, h) };
    if !matches!(how, 3 | 6 | 8) { return (rgb, w, h); }
    let mut out = vec![0; rgb.len()];
    for y in 0..nh { for x in 0..nw {
        let (sx, sy) = match how { 3 => (w - 1 - x, h - 1 - y), 6 => (y, h - 1 - x), _ => (w - 1 - y, x) };
        let (to, from) = ((y * nw + x) * 3, (sy * w + sx) * 3);
        out[to..to + 3].copy_from_slice(&rgb[from..from + 3]);
    } }
    (out, nw, nh)
}

/// A small picture's size, from what the file says if the message didn't.
pub fn shape(p: &Picture, sticker: bool) -> (i64, i64) {
    let (w, h) = crate::read::fit(p.w as i64, p.h as i64);
    if p.w as i64 <= SMALL.0 && p.h as i64 <= SMALL.1 && !sticker {
        // A little preview of a large one
        let f = (SMALL.0 as f32 / p.w as f32).min(SMALL.1 as f32 / p.h as f32);
        return ((p.w as f32 * f) as i64, (p.h as f32 * f) as i64);
    }
    if sticker { (w * 3 / 4, h * 3 / 4) } else { (w, h) }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Red left half, blue right half
    pub fn halves(w: usize, h: usize) -> Vec<u8> {
        let rgb: Vec<u8> = (0..w * h).flat_map(|i| if i % w < w / 2 { [250, 10, 10] } else { [10, 10, 250] }).collect();
        let mut out = vec![];
        jpeg_encoder::Encoder::new(&mut out, 90).encode(&rgb, w as u16, h as u16, jpeg_encoder::ColorType::Rgb).unwrap();
        out
    }
    fn red(c: u16) -> bool { c >> 11 > 25 && c & 31 < 6 }
    fn blue(c: u16) -> bool { c & 31 > 25 && c >> 11 < 6 }

    #[test]
    fn smaller_larger_and_turned() {
        let p = read(&halves(800, 400), None).unwrap();
        assert_eq!((p.w, p.h), (800, 400));
        let s = p.small(168, 84);
        assert!(red(s[10]) && blue(s[160]) && s.len() == 168 * 84);
        let little = read(&halves(40, 20), None).unwrap().small(168, 84);
        assert!(red(little[84 * 168 / 2 + 10]) && blue(little[84 * 168 / 2 + 160]));
        let mut out = vec![1u16; 240 * 320];
        p.view(&View { width: 240, height: 320, zoom: 1, x: 50, y: 50, turned: false }, &mut out);
        assert!(out[0] == 0 && red(out[160 * 240 + 20]) && blue(out[160 * 240 + 220]));
        // Its left end is at the top, and its top at the right edge.
        p.view(&View { width: 240, height: 320, zoom: 1, x: 50, y: 50, turned: true }, &mut out);
        assert!(red(out[10 * 240 + 120]) && blue(out[310 * 240 + 120]) && out[160 * 240] == 0);
        p.view(&View { width: 240, height: 320, zoom: 3, x: 0, y: 50, turned: false }, &mut out);
        assert!(red(out[160 * 240 + 20]) && red(out[160 * 240 + 220]) && red(out[240 * 20 + 20]));
    }

    #[test]
    fn broken_ones_are_no_pictures() {
        let good = halves(300, 200);
        assert!(read(b"", None).is_none() && read(b"hello", None).is_none() && read(&good[..30], None).is_none());
        for i in (0..good.len()).step_by(37) { let mut bad = good.clone(); bad[i] ^= 0x5a; let _ = read(&bad, Some((168, 112))); }
        assert!(read(b"RIFF\x10\0\0\0WEBPVP8 ", None).is_none() && read(b"\x89PNG\r\n\x1a\n", None).is_none());
    }

    #[test]
    fn what_is_sent() {
        let m = to_send(&halves(2400, 1200)).unwrap();
        assert_eq!((m.w, m.h), (1600, 800));
        assert!(m.preview.len() < 3000 && read(&m.preview, None).unwrap().w == 96);
        // Held upright: the same file with a note that says so
        let plain = halves(200, 100);
        let mut exif = vec![0xff, 0xd8, 0xff, 0xe1, 0, 34];
        exif.extend(b"Exif\0\0MM\0\x2a\0\0\0\x08\0\x01\x01\x12\0\x03\0\0\0\x01\0\x06\0\0\0\0\0\0");
        exif.extend(&plain[2..]);
        let m = to_send(&exif).unwrap();
        assert_eq!((m.w, m.h), (100, 200));
        let p = read(&m.jpeg, None).unwrap().small(100, 200);
        assert!(red(p[20 * 100 + 50]) && blue(p[180 * 100 + 50]));
    }

    #[test]
    fn waves_of_colour() {
        // The example of blurha.sh
        let p = blurhash("LEHV6nWB2yk8pyo0adR*.7kCMdnj").unwrap();
        assert_eq!((p.w, p.h, p.data.len()), (32, 24, 32 * 24 * 3));
        let (top, bottom) = (p.at(16, 1), p.at(16, 22));
        assert!(top[2] > 150 && top[0] > 120 && bottom[0] < top[0], "{top:?} {bottom:?}");
        // And back into the same letters, or nearly: red on the left, blue on the right
        let two = Picture { w: 64, h: 48, n: 3, data: (0..64 * 48).flat_map(|i| if i % 64 < 32 { [255, 0, 0] } else { [0, 0, 255] }).collect() };
        let p = blurhash(&two.to_blurhash()).unwrap();
        let at = |x: usize| &p.data[(12 * p.w + x) * 3..][..3];
        assert!(at(4)[0] > 220 && at(4)[2] < 110 && at(28)[2] > 220 && at(28)[0] < 110, "{:?} {:?}", at(4), at(28));
        assert!(blurhash("").is_none() && blurhash("LEHV6nWB2yk8pyo0adR*.7kCMdn").is_none() && blurhash("L\u{e9}HV6nWB2yk8pyo0adR*.7kCMdn").is_none());
        assert!(preview(b"blurhash:00OZZy").is_none_or(|p| p.w == 32));
    }

    #[test]
    fn holes_of_a_sticker() {
        let p = Picture { w: 2, h: 1, n: 4, data: vec![255, 0, 0, 255, 0, 0, 0, 0] };
        let s = p.small(2, 1);
        assert!(red(s[0]) && s[1] == CLEAR);
    }
}
