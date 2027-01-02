//! Files. Each is sealed with a key of its own, which only travels inside the message.
//! They come and go piece by piece, since a film can be larger than the phone's memory.
use super::{Signal, tell::{Fate, fate}};
use crate::net::{Got, Out};
use crate::store::Kind;
use aes::cipher::{BlockModeDecrypt, KeyIvInit, block_padding::Pkcs7};
use futures::AsyncReadExt;
use hmac::{Hmac, KeyInit, Mac};
use libsignal_service::proto::{AttachmentPointer, attachment_pointer::Flags};
use libsignal_service::push_service::ServiceError;
use libsignal_service::sender::{AttachmentSpec, AttachmentUploadError};
use prost::Message;
use sha2::{Digest, Sha256};
use std::io::Write;
use std::path::Path;
use std::time::Duration;
use tokio::time::timeout;

const PIECE: usize = 64 * 1024;
const STUCK: Duration = Duration::from_secs(60);
const LARGEST: u64 = 100 << 20;   // as Signal's own apps
const TEXT: u64 = 256 * 1024;
const BLOCK: usize = 16;
const SEAL: usize = 32;

#[derive(Debug)]
pub enum Wrong { Sealed, Large, Disk(std::io::Error), Net(ServiceError) }

/// Opens a file as it comes: 16 bytes to begin with, the sealed file, and 32 bytes that
/// prove that nobody touched it. Only when those are right may anybody look at it.
pub struct Opener { key: [u8; 64], begin: Vec<u8>, aes: Option<cbc::Decryptor<aes::Aes256>>, held: Vec<u8>, mac: Hmac<Sha256>, all: Sha256, left: u64 }
impl Opener {
    /// Size is that of the file itself. It was made longer, so that nobody can tell it by that.
    pub fn new(key: [u8; 64], size: u64) -> Opener {
        Opener { mac: <Hmac<Sha256> as KeyInit>::new_from_slice(&key[32..]).expect("any length"), key, begin: vec![], aes: None, held: vec![], all: Sha256::new(), left: size }
    }

    pub fn more(&mut self, mut piece: &[u8], out: &mut impl Write) -> std::io::Result<()> {
        self.all.update(piece);
        if self.aes.is_none() {
            let n = (BLOCK - self.begin.len()).min(piece.len());
            self.begin.extend_from_slice(&piece[..n]);
            piece = &piece[n..];
            if self.begin.len() < BLOCK { return Ok(()); }
            self.mac.update(&self.begin);
            self.aes = cbc::Decryptor::new_from_slices(&self.key[..32], &self.begin).ok();
        }
        self.held.extend_from_slice(piece);
        // The last block is padding, and after it comes the proof.
        let sure = self.held.len().saturating_sub(SEAL + BLOCK) / BLOCK * BLOCK;
        if sure == 0 { return Ok(()); }
        let mut sealed: Vec<u8> = self.held.drain(..sure).collect();
        self.mac.update(&sealed);
        if let Some(aes) = &mut self.aes { for block in sealed.chunks_exact_mut(BLOCK) { aes.decrypt_block(block.try_into().expect("16 bytes")); } }
        self.give(&sealed, out)
    }
    fn give(&mut self, open: &[u8], out: &mut impl Write) -> std::io::Result<()> {
        let n = (open.len() as u64).min(self.left);
        self.left -= n;
        out.write_all(&open[..n as usize])
    }

    pub fn end(mut self, digest: &[u8], out: &mut impl Write) -> Result<(), Wrong> {
        if self.held.len() < SEAL + BLOCK { return Err(Wrong::Sealed); }
        let proof = self.held.split_off(self.held.len() - SEAL);
        let mut last = std::mem::take(&mut self.held);
        self.mac.update(&last);
        if self.mac.clone().verify_slice(&proof).is_err() || self.all.clone().finalize().as_slice() != digest { return Err(Wrong::Sealed); }
        let aes = self.aes.take().ok_or(Wrong::Sealed)?;
        let open = aes.decrypt_padded::<Pkcs7>(&mut last).map_err(|_| Wrong::Sealed)?.to_vec();
        self.give(&open, out).map_err(Wrong::Disk)?;
        if self.left == 0 { Ok(()) } else { Err(Wrong::Sealed) }
    }
}

pub fn about(kind: &str) -> AttachmentSpec { AttachmentSpec { content_type: kind.into(), ..AttachmentSpec::default() } }

/// What kind of file it is, by its name. The others only need it to choose how to show it.
fn kind_of(name: &str) -> &'static str {
    match name.rsplit('.').next().unwrap_or("").to_ascii_lowercase().as_str() {
        "pdf" => "application/pdf", "txt" => "text/plain", "zip" => "application/zip", "jpg" | "jpeg" => "image/jpeg", "png" => "image/png", "gif" => "image/gif", "webp" => "image/webp",
        "mp3" => "audio/mpeg", "m4a" => "audio/mp4", "ogg" | "opus" => "audio/ogg", "wav" => "audio/wav", "mp4" => "video/mp4", "vcf" => "text/vcard", "epub" => "application/epub+zip",
        "doc" => "application/msword", "docx" => "application/vnd.openxmlformats-officedocument.wordprocessingml.document",
        "xls" => "application/vnd.ms-excel", "xlsx" => "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
        _ => "application/octet-stream",
    }
}

impl Signal {
    async fn load(&self, p: &AttachmentPointer, out: &mut impl Write, most: u64) -> Result<(), Wrong> {
        let line = self.line().ok_or(Wrong::Net(ServiceError::Timeout { reason: "offline" }))?;
        let key: [u8; 64] = p.key().try_into().map_err(|_| Wrong::Sealed)?;
        let size = p.size() as u64;
        // What surrounds a file adds a little.
        let room = size + size / 10 + 1024;
        if size > most { return Err(Wrong::Large); }
        let mut push = line.push.clone();
        let mut file = timeout(STUCK, push.get_attachment(p)).await.unwrap_or(Err(ServiceError::Timeout { reason: "no answer" })).map_err(Wrong::Net)?;
        let (mut opener, mut piece, mut came) = (Opener::new(key, size), vec![0u8; PIECE], 0u64);
        loop {
            let n = match timeout(STUCK, file.stream.read(&mut piece)).await { Ok(Ok(n)) => n, _ => return Err(Wrong::Net(ServiceError::Timeout { reason: "no answer" })) };
            if n == 0 { break; }
            came += n as u64;
            if came > room { return Err(Wrong::Large); }
            opener.more(&piece[..n], out).map_err(Wrong::Disk)?;
            tokio::task::yield_now().await;
        }
        opener.end(p.digest(), out)
    }

    pub async fn fetch(&self, source: &[u8], to: &Path, most: u64) -> Got {
        let Ok(p) = AttachmentPointer::decode(source) else { return Got::Gone };
        let Ok(file) = std::fs::File::create(to) else { return Got::NoRoom };
        let mut out = std::io::BufWriter::with_capacity(PIECE, file);
        let done = self.load(&p, &mut out, most).await.and_then(|_| out.flush().map_err(Wrong::Disk));
        drop(out);
        match done {
            Ok(()) => { use std::os::unix::fs::PermissionsExt; let _ = std::fs::set_permissions(to, std::fs::Permissions::from_mode(0o640)); return Got::All; }
            Err(e) => {
                let _ = std::fs::remove_file(to);
                match e {
                    Wrong::Disk(e) => { log::error!("{e}"); Got::NoRoom }
                    Wrong::Large => Got::NoRoom,
                    Wrong::Sealed => { log::warn!("a file that isn't what it should be"); Got::Gone }
                    Wrong::Net(e) => { log::info!("a file: {}", super::join::plain(&e)); if gone(&e) { Got::Gone } else { Got::NoAnswer } }
                }
            }
        }
    }

    pub async fn fetch_small(&self, p: &AttachmentPointer) -> Option<Vec<u8>> {
        let mut out = vec![];
        timeout(Duration::from_secs(20), self.load(p, &mut out, TEXT)).await.ok()?.ok().map(|_| out)
    }

    pub async fn upload_bytes(&self, bytes: Vec<u8>, about: AttachmentSpec) -> Result<AttachmentPointer, Fate> {
        if bytes.len() as u64 > LARGEST { return Err(Fate::Never); }
        let line = self.line().ok_or(Fate::Later)?;
        let mut sender = self.sender(&line).await.map_err(|e| fate(&e))?;
        let spec = AttachmentSpec { length: bytes.len(), ..about };
        sender.upload_attachment(spec, bytes, &mut rand::rng()).await.map_err(|e| match e { AttachmentUploadError::ServiceError(e) => { log::info!("sending a file: {}", super::join::plain(&e)); fate(&e) } AttachmentUploadError::IoError(_) => Fate::Later })
    }

    pub async fn upload(&self, out: &Out) -> Result<AttachmentPointer, Fate> {
        // One that is still at Signal doesn't have to go there again.
        if let Ok(p) = AttachmentPointer::decode(out.source.as_slice()) && p.key.is_some() && crate::app::now_ms() as u64 - p.upload_timestamp().min(crate::app::now_ms() as u64) < 20 * 24 * 3600 * 1000 { return Ok(p); }
        if !out.here { return Err(Fate::Never); }
        let _alone = self.files.acquire().await;
        let path = out.file.clone();
        let bytes = tokio::task::spawn_blocking(move || std::fs::read(path)).await.ok().and_then(Result::ok).ok_or(Fate::Never)?;
        let kind = match out.kind { Kind::Photo => "image/jpeg", Kind::Video | Kind::Gif => "video/mp4", Kind::Voice if bytes.get(4..8) == Some(b"ftyp") => "audio/mp4", Kind::Voice => "audio/ogg", Kind::Sticker => "image/webp", _ => kind_of(&out.name) };
        let (w, h) = (u32::try_from(out.size.0).ok().filter(|w| *w > 0), u32::try_from(out.size.1).ok().filter(|h| *h > 0));
        let spec = AttachmentSpec { file_name: (!out.name.is_empty()).then(|| out.name.clone()), width: w, height: h, voice_note: Some(out.kind == Kind::Voice), borderless: Some(out.kind == Kind::Sticker), ..about(kind) };
        let mut p = self.upload_bytes(bytes, spec).await?;
        p.blur_hash = crate::picture::preview(&out.preview).map(|p| p.to_blurhash());
        if out.kind == Kind::Gif { p.flags = Some(p.flags() | Flags::Gif as u32); }
        if matches!(out.kind, Kind::Voice | Kind::Sound) { p.audio_duration_seconds = Some(out.seconds as f32); p.audio_waveform = (!out.bars.is_empty()).then(|| out.bars.iter().take(100).map(|b| (*b as u32 * 255 / 100).min(255) as u8).collect()); }
        Ok(p)
    }
}

fn gone(e: &ServiceError) -> bool {
    match e { ServiceError::Http(e) => e.status().is_some_and(|s| matches!(s.as_u16(), 403 | 404 | 410)), ServiceError::NotFoundError => true, _ => false }
}
