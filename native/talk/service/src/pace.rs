//! When to be online, and when the phone may sleep.
//!
//! No message arrives while the phone sleeps: it drops Wi-Fi, and mobile data doesn't
//! wake it. So whoever wants them at once keeps it awake, which costs battery. Else it
//! wakes up every quarter of an hour for a look, and stays as long as a talk goes on.
//! The shell holds the phone awake and wakes it. This only says what for.
use std::time::Duration;
use tokio::time::Instant;

pub const ALWAYS: i64 = 0;
pub const SOMETIMES: i64 = 1;
pub const OPEN: i64 = 2;

pub const EVERY: Duration = Duration::from_secs(15 * 60);
const FIND: Duration = Duration::from_secs(45);     // For a network, and then for its messages
const CAUGHT_UP: Duration = Duration::from_secs(8); // What came since the last time is there
const TALK: Duration = Duration::from_secs(5 * 60); // The answer comes while the phone is still at hand
const DARK: Duration = Duration::from_secs(20);

pub struct Pace { talk: Instant, look: Instant, next: Instant, trying: Instant, on: bool, lit: bool }

#[derive(Clone, Copy, Default, Debug)]
pub struct Now { pub stay: i64, pub busy: bool, pub sounds: bool, pub lit: bool, pub online: bool }

#[derive(Clone, Copy, Default, Debug, PartialEq)]
pub struct Plan { pub on: bool, pub awake: bool, pub wakes: bool }

impl Pace {
    pub fn new(now: Instant) -> Pace { Pace { talk: now, look: now, next: now + EVERY, trying: now, on: false, lit: false } }

    pub fn look(&mut self, now: Instant) { self.look = now + FIND; self.trying = now + FIND; self.next = now + EVERY; }
    pub fn caught_up(&mut self, now: Instant) { self.look = self.look.min(now + CAUGHT_UP); }
    pub fn talks(&mut self, now: Instant) { self.talk = now + TALK; }

    pub fn plan(&mut self, now: Instant, f: Now) -> Plan {
        let sometimes = f.stay == SOMETIMES;
        if sometimes && self.lit && !f.lit { self.look = self.look.max(now + DARK); }
        self.lit = f.lit;
        if f.stay != OPEN && now >= self.next { self.look(now); }
        let on = f.stay == ALWAYS || f.busy || now < self.talk || now < self.look || (sometimes && f.lit);
        // Where there's no network, waiting for one with the phone awake only costs battery.
        if f.online || (on && !self.on) { self.trying = now + FIND; }
        self.on = on;
        let awake = on && now < self.trying;
        if awake { self.next = now + EVERY; }
        Plan { on, awake: awake || f.sounds, wakes: f.stay != OPEN && !awake }
    }

    /// When the plan may change by itself
    pub fn next(&self, now: Instant) -> Option<Instant> { [self.talk, self.look, self.next, self.trying].into_iter().filter(|t| *t > now).min() }
}

#[cfg(test)]
mod tests {
    use super::*;
    fn s(n: u64) -> Duration { Duration::from_secs(n) }

    #[test]
    fn a_look_now_and_then() {
        let t = Instant::now();
        let mut p = Pace::new(t);
        let f = Now { stay: SOMETIMES, ..Now::default() };
        assert_eq!(p.plan(t, f), Plan { on: false, awake: false, wakes: true });
        assert_eq!(p.next(t), Some(t + EVERY));
        // The shell may wake it earlier by its own clock, since this one stands still in sleep.
        let t = t + s(3);
        p.look(t);
        assert!(p.plan(t, f).awake);
        let on = Now { online: true, ..f };
        assert!(p.plan(t + s(10), on).awake);
        p.caught_up(t + s(11));
        assert!(p.plan(t + s(18), on).awake);
        assert_eq!(p.plan(t + s(19), on), Plan { on: false, awake: false, wakes: true });
        // By itself too, while the phone is awake
        assert!(!p.plan(t + s(900), f).on);
        assert!(p.plan(t + s(919), f).on);
        // No network
        assert!(p.plan(t + s(919 + 44), f).awake);
        assert!(!p.plan(t + s(919 + 46), f).awake);
    }

    #[test]
    fn a_talk_keeps_it_awake_for_a_while() {
        let t = Instant::now();
        let mut p = Pace::new(t);
        let f = Now { stay: SOMETIMES, online: true, ..Now::default() };
        p.talks(t);
        assert!(p.plan(t + s(299), f).awake);
        assert!(!p.plan(t + s(301), f).awake);
        // A lit screen keeps it online, and a moment longer
        assert!(p.plan(t + s(400), Now { lit: true, ..f }).on);
        assert!(p.plan(t + s(500), f).on);
        assert!(!p.plan(t + s(521), f).on);
    }

    #[test]
    fn always_and_only_while_open() {
        let t = Instant::now();
        let mut p = Pace::new(t);
        let f = Now { stay: ALWAYS, ..Now::default() };
        assert!(p.plan(t, f).awake);
        assert!(p.plan(t + s(44), Now { online: true, ..f }).awake);
        assert!(p.plan(t + s(5000), Now { online: true, ..f }).awake);
        // The network is gone. It stays ready to connect, but the phone may sleep and look again later.
        assert!(p.plan(t + s(5044), f).awake);
        assert_eq!(p.plan(t + s(5046), f), Plan { on: true, awake: false, wakes: true });
        assert!(p.plan(t + s(5045) + EVERY, f).awake);

        let mut p = Pace::new(t);
        let f = Now { stay: OPEN, ..Now::default() };
        assert_eq!(p.plan(t + s(1000), f), Plan::default());
        assert_eq!(p.plan(t + s(1001), Now { lit: true, ..f }), Plan::default());
        assert!(p.plan(t + s(1002), Now { busy: true, ..f }).awake);
        assert_eq!(p.plan(t + s(1003), Now { sounds: true, ..f }), Plan { on: false, awake: true, wakes: false });
    }
}
