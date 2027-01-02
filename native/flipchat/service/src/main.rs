// Signal and Telegram for the OpenFlip shell, as one. It keeps the chats, and
// each network runs beside it. See docs/flipchat.md.
//
//     openflip-flipchat             # as systemd starts it
//     openflip-flipchat DIR SOCKET  # on a PC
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
mod telegram;

use std::path::PathBuf;

/// The journal gets this service's own troubles. The libraries say who wrote and
/// what came, which is nobody's business, so only their errors pass, without details.
struct Log;
impl log::Log for Log {
    fn enabled(&self, m: &log::Metadata) -> bool { m.target().starts_with("openflip_flipchat") || m.level() <= log::Level::Error }
    fn log(&self, r: &log::Record) {
        if !self.enabled(r.metadata()) { return; }
        let sign = match r.level() { log::Level::Error => 3, log::Level::Warn => 4, _ => 6 };
        if r.target().starts_with("openflip_flipchat") { eprintln!("<{sign}>{}", r.args()); } else { eprintln!("<{sign}>{} had an error, line {}", r.target(), r.line().unwrap_or(0)); }
    }
    fn flush(&self) {}
}

fn start(net: net::Net, dir: PathBuf, voice: net::Voice) -> tokio::sync::mpsc::UnboundedSender<net::Ask> {
    match net { net::Net::Telegram => telegram::start(dir, voice), net::Net::Signal => { let (ask, asked) = tokio::sync::mpsc::unbounded_channel(); let _ = (voice, asked); ask } }
}

fn main() -> std::process::ExitCode {
    let _ = log::set_logger(&Log).map(|_| log::set_max_level(log::LevelFilter::Info));
    let mut args = std::env::args_os().skip(1);
    let dir = args.next().or_else(|| std::env::var_os("STATE_DIRECTORY")).map(PathBuf::from).unwrap_or_else(|| ".".into());
    let socket = args.next().map(PathBuf::from);
    // One thread does all the talking. A few more, which come and go, read files and wait for the web.
    let runtime = match tokio::runtime::Builder::new_current_thread().enable_all().max_blocking_threads(8).thread_keep_alive(std::time::Duration::from_secs(3)).build() {
        Ok(r) => r, Err(e) => { log::error!("{e}"); return 1.into() }
    };
    let result: Result<(), Box<dyn std::error::Error>> = runtime.block_on(async {
        let (notes, noted) = tokio::sync::mpsc::unbounded_channel();
        let app = app::App::new(&dir, shell::Shell::open(socket.as_deref())?, notes.clone(), Box::new(start))?;
        let mut end = tokio::signal::unix::signal(tokio::signal::unix::SignalKind::terminate())?;
        tokio::spawn(async move { end.recv().await; let _ = notes.send(app::Note::Quit); });
        app.run(noted).await;
        Ok(())
    });
    // Without waiting for a download that hangs
    runtime.shutdown_timeout(std::time::Duration::from_secs(1));
    match result { Ok(()) => 0.into(), Err(e) => { log::error!("{e}"); 1.into() } }
}
