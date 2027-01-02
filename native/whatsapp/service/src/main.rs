// WhatsApp for the OpenFlip shell. It is a linked device of the owner's account,
// as WhatsApp Web is one. See docs/whatsapp.md.
//
//     openflip-whatsapp             # as systemd starts it
//     openflip-whatsapp DIR SOCKET  # on a PC
mod app;
mod film;
mod net;
mod number;
mod pace;
mod picture;
mod play;
mod read;
mod screen;
mod shell;
mod sound;
mod store;

use std::os::unix::fs::PermissionsExt;
use std::path::PathBuf;

/// The journal gets this service's own troubles. The library says who wrote and
/// what came, which is nobody's business, so only its errors pass, without details.
struct Log;
impl log::Log for Log {
    fn enabled(&self, m: &log::Metadata) -> bool { m.target().starts_with("openflip_whatsapp") || m.level() <= log::Level::Error }
    fn log(&self, r: &log::Record) {
        if !self.enabled(r.metadata()) { return; }
        let sign = match r.level() { log::Level::Error => 3, log::Level::Warn => 4, _ => 6 };
        if r.target().starts_with("openflip_whatsapp") { eprintln!("<{sign}>{}", r.args()); } else { eprintln!("<{sign}>{} had an error, line {}", r.target(), r.line().unwrap_or(0)); }
    }
    fn flush(&self) {}
}

fn main() -> std::process::ExitCode {
    let _ = log::set_logger(&Log).map(|_| log::set_max_level(log::LevelFilter::Info));
    let mut args = std::env::args_os().skip(1);
    let dir = args.next().or_else(|| std::env::var_os("STATE_DIRECTORY")).map(PathBuf::from).unwrap_or_else(|| ".".into());
    let socket = args.next().map(PathBuf::from);
    // The keys to the account are for nobody else. The chats are for the shell too, and systemd says who that is.
    let _ = std::fs::OpenOptions::new().create(true).append(true).open(dir.join("session.db")).and_then(|f| f.set_permissions(std::fs::Permissions::from_mode(0o600)));
    let _ = std::fs::create_dir_all(dir.join("files")).and_then(|_| std::fs::set_permissions(dir.join("files"), std::fs::Permissions::from_mode(0o700)));
    // One thread does all the talking. A few more, which come and go, read files and wait for the web.
    let runtime = match tokio::runtime::Builder::new_current_thread().enable_all().max_blocking_threads(8).thread_keep_alive(std::time::Duration::from_secs(3)).build() {
        Ok(r) => r, Err(e) => { log::error!("{e}"); return 1.into() }
    };
    let result: Result<(), Box<dyn std::error::Error>> = runtime.block_on(async {
        let (notes, noted) = tokio::sync::mpsc::unbounded_channel();
        let (past, passed) = tokio::sync::mpsc::channel(2);
        let app = app::App::new(&dir, shell::Shell::open(socket.as_deref())?, notes.clone(), past)?;
        let mut end = tokio::signal::unix::signal(tokio::signal::unix::SignalKind::terminate())?;
        tokio::spawn(async move { end.recv().await; let _ = notes.send(app::Note::Quit); });
        app.run(noted, passed).await;
        Ok(())
    });
    // Without waiting for a download that hangs
    runtime.shutdown_timeout(std::time::Duration::from_secs(1));
    match result { Ok(()) => 0.into(), Err(e) => { log::error!("{e}"); 1.into() } }
}
