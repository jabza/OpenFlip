//! When to be online, and when the phone may sleep.
//!
//! A packet wakes the phone. So as long as there is a connection, it sleeps, and what somebody
//! writes still comes at once. Only the connection has to be kept: each network ends one that
//! was quiet for too long, and nobody says so when a router forgot it. So the phone wakes now
//! and then for a sign of life, which takes three seconds. Whoever wants to spare the battery
//! lets it look every quarter of an hour instead, or only while the tool is open.
//! The shell holds the phone awake and wakes it. This only says what for.

pub const ALWAYS: i64 = 0;
pub const SOMETIMES: i64 = 1;
#[cfg(test)]
pub const OPEN: i64 = 2;

/// Of a clock that goes on while the phone sleeps, in ms
pub type Time = i64;
pub fn clock() -> Time {
    let mut t = libc::timespec { tv_sec: 0, tv_nsec: 0 };
    unsafe { libc::clock_gettime(libc::CLOCK_BOOTTIME, &mut t); }
    t.tv_sec as i64 * 1000 + t.tv_nsec as i64 / 1_000_000
}

pub const EVERY: Time = 15 * 60_000;
const FIND: Time = 45_000;     // For a network, and then for its messages
const CAUGHT_UP: Time = 8_000; // What came since the last time is there
const TALK: Time = 5 * 60_000; // The answer comes while the phone is still at hand
const DARK: Time = 20_000;
const AGAIN: Time = 60_000;    // Without a network it tries again after this, then twice as long, and so on.

pub struct Pace { talk: Time, look: Time, next: Time, trying: Time, tries: u32, on: bool, lit: bool }

/// Whether any network is there, whether all are and have told everything, and when the next sign of life is due
#[derive(Clone, Copy, Default, Debug)]
pub struct Now { pub stay: i64, pub busy: bool, pub sounds: bool, pub lit: bool, pub some: bool, pub all: bool, pub beat: Time }

#[derive(Clone, Copy, Default, Debug, PartialEq)]
pub struct Plan { pub on: bool, pub awake: bool, pub wakes: Option<Time>, pub again: bool }

impl Pace {
    pub fn new(now: Time) -> Pace { Pace { talk: now, look: now, next: now + EVERY, trying: now, tries: 0, on: false, lit: false } }

    pub fn look(&mut self, now: Time) { (self.look, self.trying, self.next) = (now + FIND, now + FIND, now + EVERY); }
    pub fn caught_up(&mut self, now: Time) { self.look = self.look.min(now + CAUGHT_UP); }
    pub fn talks(&mut self, now: Time) { self.talk = now + TALK; }

    pub fn plan(&mut self, now: Time, f: Now) -> Plan {
        if f.stay == ALWAYS { return self.always(now, f); }
        let sometimes = f.stay == SOMETIMES;
        if sometimes && self.lit && !f.lit { self.look = self.look.max(now + DARK); }
        self.lit = f.lit;
        if sometimes && now >= self.next { self.look(now); }
        let on = f.busy || now < self.talk || now < self.look || (sometimes && f.lit);
        // Where there's no network, waiting for one with the phone awake only costs battery.
        if f.some || (on && !self.on) { self.trying = now + FIND; }
        self.on = on;
        let awake = on && now < self.trying;
        if awake { self.next = now + EVERY; }
        Plan { on, awake: awake || f.sounds, wakes: (sometimes && !awake).then_some(self.next), again: false }
    }

    fn always(&mut self, now: Time, f: Now) -> Plan {
        if f.all || !self.on { (self.trying, self.tries) = (now + FIND, 0); }
        (self.on, self.lit) = (true, f.lit);
        let again = !f.all && now >= self.trying && now >= self.next;
        if again { self.trying = now + FIND; self.tries += 1; }
        let tries = !f.all && now < self.trying;
        if tries || f.all { self.next = self.trying + (AGAIN << self.tries.min(4)).min(EVERY); }
        let awake = f.busy || tries;
        let due = if f.all { f.beat } else if f.some { f.beat.min(self.next) } else { self.next };
        Plan { on: true, awake: awake || f.sounds, wakes: (!awake).then_some(due), again }
    }

    /// When the plan may change by itself
    pub fn next(&self, now: Time) -> Option<Time> { [self.talk, self.look, self.next, self.trying].into_iter().filter(|t| *t > now).min() }
}

#[cfg(test)]
mod tests {
    use super::*;
    const T: Time = 1_000_000;
    fn s(n: i64) -> Time { T + n * 1000 }

    #[test]
    fn a_look_now_and_then() {
        let mut p = Pace::new(T);
        let f = Now { stay: SOMETIMES, ..Now::default() };
        assert_eq!(p.plan(T, f), Plan { wakes: Some(T + EVERY), ..Plan::default() });
        assert_eq!(p.next(T), Some(T + EVERY));
        p.look(s(3));
        assert!(p.plan(s(3), f).awake);
        let on = Now { some: true, ..f };
        assert!(p.plan(s(13), on).awake);
        p.caught_up(s(14));
        assert!(p.plan(s(21), on).awake);
        assert_eq!(p.plan(s(22), on), Plan { wakes: Some(s(21) + EVERY), ..Plan::default() });
        // By itself too, while the phone is awake
        assert!(!p.plan(s(903), f).on);
        assert!(p.plan(s(922), f).on);
        // No network
        assert!(p.plan(s(922 + 44), f).awake);
        assert!(!p.plan(s(922 + 46), f).awake);
    }

    #[test]
    fn a_talk_keeps_it_awake_for_a_while() {
        let mut p = Pace::new(T);
        let f = Now { stay: SOMETIMES, some: true, ..Now::default() };
        p.talks(T);
        assert!(p.plan(s(299), f).awake);
        assert!(!p.plan(s(301), f).awake);
        // A lit screen keeps it online, and a moment longer
        assert!(p.plan(s(400), Now { lit: true, ..f }).on);
        assert!(p.plan(s(500), f).on);
        assert!(!p.plan(s(521), f).on);
    }

    #[test]
    fn at_once() {
        let mut p = Pace::new(T);
        let f = Now { stay: ALWAYS, ..Now::default() };
        assert_eq!(p.plan(T, f), Plan { on: true, awake: true, wakes: None, again: false });
        // Connected, and what came meanwhile is still on its way
        assert!(p.plan(s(10), Now { some: true, ..f }).awake);
        // All is there. The phone sleeps, stays connected and wakes for a sign of life.
        let fine = Now { some: true, all: true, beat: s(100), ..f };
        assert_eq!(p.plan(s(20), fine), Plan { on: true, awake: false, wakes: Some(s(100)), again: false });
        assert!(p.plan(s(21), Now { busy: true, ..fine }).awake);
        assert_eq!(p.plan(s(5000), Now { beat: s(5080), ..fine }).wakes, Some(s(5080)));
        // The network is gone. For a while it waits for another one, then it tries now and then.
        assert!(p.plan(s(5001), f).awake);
        assert!(p.plan(s(5044), f).awake);
        assert_eq!(p.plan(s(5046), f), Plan { on: true, awake: false, wakes: Some(s(5045 + 60)), again: false });
        assert_eq!(p.plan(s(5105), f), Plan { on: true, awake: true, wakes: None, again: true });
        assert!(!p.plan(s(5106), f).again);
        assert_eq!(p.plan(s(5150), f).wakes, Some(s(5150 + 120)));
        for _ in 0..9 { let t = p.next; assert!(p.plan(t, f).again); p.plan(t + FIND, f); }
        assert_eq!(p.next - p.trying, EVERY);
        // One of them is back. It gets its signs of life while the other one is looked for.
        let t = p.trying + 1;
        assert_eq!(p.plan(t, Now { some: true, beat: t + 80_000, ..f }).wakes, Some(t + 80_000));
        assert!(!p.plan(t, Now { beat: t + 80_000, ..fine }).awake);
        assert_eq!(p.tries, 0);
    }

    #[test]
    fn only_while_open() {
        let mut p = Pace::new(T);
        let f = Now { stay: OPEN, ..Now::default() };
        assert_eq!(p.plan(s(1000), f), Plan::default());
        assert_eq!(p.plan(s(1001), Now { lit: true, ..f }), Plan::default());
        assert!(p.plan(s(1002), Now { busy: true, ..f }).awake);
        assert_eq!(p.plan(s(1003), Now { sounds: true, ..f }), Plan { awake: true, ..Plan::default() });
    }
}
