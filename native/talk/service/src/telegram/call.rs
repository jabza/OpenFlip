//! Calls of Telegram. Its library agrees on a key with the other side and learns the
//! ways there. From then on openflip-calls carries the sound and the pictures.
use super::*;
use crate::carry::{Agreed, Bytes, Over, Relay};

const VERSIONS: [&str; 2] = ["11.0.0", "10.0.0"]; // that openflip-calls has of Telegram's engine, the best one first
const CONNECT: f64 = 30.0;                        // Seconds that Telegram's own apps wait as well
const QUIET: f64 = 10.0;

/// A call by the service's number and by the library's, which is 0 until it says one
pub(super) struct Talk { id: u64, td: i64, unique: i64, hung: bool }

fn protocol() -> Value { json!({"@type": "callProtocol", "udp_p2p": true, "udp_reflector": true, "min_layer": 65, "max_layer": 92, "library_versions": VERSIONS}) }

impl Telegram {
    pub(super) fn calling(&mut self, what: Calling) {
        match what {
            Calling::Ring { who, id, video } => {
                self.talks.push(Talk { id, td: 0, unique: 0, hung: false });
                self.td.tell(json!({"@type": "createCall", "user_id": super::id(&who), "protocol": protocol(), "is_video": video}), Later::Calls(id));
            }
            Calling::PickUp(id) => if let Some(t) = self.talk(id) { let td = t.td; self.td.say(json!({"@type": "acceptCall", "call_id": td, "protocol": protocol()})); },
            Calling::HangUp { id, seconds, lost, busy } => if let Some(t) = self.talk(id) {
                t.hung = true;
                let (td, unique) = (t.td, t.unique);
                if busy { self.turned_away.push(unique); }
                if td != 0 { self.td.say(json!({"@type": "discardCall", "call_id": td, "is_disconnected": lost, "duration": seconds, "connection_id": "0"})); }
            },
            Calling::Signal(id, data) => if let Some(t) = self.talk(id) { let td = t.td; self.td.say(json!({"@type": "sendCallSignalingData", "call_id": td, "data": BASE64_STANDARD.encode(data.0)})); },
            Calling::Ways | Calling::Tell { .. } => {} // for Signal
        }
    }
    fn talk(&mut self, id: u64) -> Option<&mut Talk> { self.talks.iter_mut().find(|t| t.id == id) }

    /// The library's number for a call that the owner makes. It comes with the answer, or with the news.
    fn known(&mut self, id: u64, number: i64) {
        let Some(t) = self.talk(id).filter(|t| t.td == 0) else { return };
        t.td = number;
        if t.hung { self.td.say(json!({"@type": "discardCall", "call_id": number, "duration": 0, "connection_id": "0"})); }
    }
    pub(super) fn called(&mut self, id: u64, answer: Answer) {
        match answer {
            Ok(v) => self.known(id, int(&v["id"])),
            Err(f) => { self.talks.retain(|t| t.id != id); self.say(Called::Over(id, refusal(f.code, &f.message))); }
        }
    }
    fn say(&self, what: Called) { self.voice.say(Said::Call(what)); }

    pub(super) fn call(&mut self, c: &Value) {
        let (td, mine, state) = (int(&c["id"]), is(&c["is_outgoing"]), &c["state"]);
        let new = !self.talks.iter().any(|t| t.td == td);
        if new && mine {
            let Some(id) = self.talks.iter().find(|t| t.td == 0).map(|t| t.id) else { return };
            self.known(id, td);
        } else if new {
            if kind(state) != "callStatePending" { return; }
            self.talks.push(Talk { id: td as u64, td, unique: int(&c["unique_id"]), hung: false });
            self.say(Called::Rings { who: key(int(&c["user_id"])), id: td as u64, video: is(&c["is_video"]) });
            return;
        }
        let Some(t) = self.talks.iter().find(|t| t.td == td) else { return };
        let (id, hung) = (t.id, t.hung);
        let over = match kind(state) {
            "callStateDiscarded" => match kind(&state["reason"]) {
                "callDiscardReasonMissed" => Over::Unanswered,
                "callDiscardReasonDeclined" => Over::Declined,
                "callDiscardReasonDisconnected" => Over::Failed,
                _ => Over::HungUp,
            },
            "callStateError" => refusal(int(&state["error"]["code"]), words(&state["error"]["message"])),
            _ if hung => return,
            "callStatePending" => { if mine && is(&state["is_received"]) { self.say(Called::RingsThere(id)); } return; }
            "callStateExchangingKeys" => return self.say(Called::Joins(id)),
            "callStateReady" => match agreed(mine, state) {
                Some(a) => return self.say(Called::Begin(id, Box::new(a))),
                None => { log::error!("No way to carry a call: {}", state["protocol"]["library_versions"]); self.calling(Calling::HangUp { id, seconds: 0, lost: true, busy: false }); Over::Failed }
            },
            _ => return,
        };
        self.talks.retain(|t| t.id != id);
        self.say(Called::Over(id, over));
    }
    pub(super) fn signal(&self, v: &Value) {
        let Some(t) = self.talks.iter().find(|t| t.td == int(&v["call_id"])) else { return };
        if let Ok(data) = BASE64_STANDARD.decode(words(&v["data"])) { self.say(Called::Signal(t.id, Bytes(data))); }
    }

    /// Whether the chat's line about a call is no news: somebody else hung up before, or the owner declined.
    pub(super) fn knows_call(&mut self, c: &Value) -> bool {
        if kind(c) != "messageCall" || kind(&c["discard_reason"]) != "callDiscardReasonDeclined" { return false; }
        let was = self.turned_away.len();
        self.turned_away.retain(|u| *u != int(&c["unique_id"]));
        was == self.turned_away.len()
    }
}

fn refusal(code: i64, message: &str) -> Over {
    if message.contains("PRIVACY") || message.contains("BLOCKED") || code == 403 { Over::NotAllowed } else if message.contains("timeout") { Over::Unanswered } else { Over::Failed }
}

fn agreed(outgoing: bool, state: &Value) -> Option<Agreed> {
    let versions = list(&state["protocol"]["library_versions"]);
    let version = versions.iter().map(words).find(|v| VERSIONS.contains(v))?.to_string();
    let key = BASE64_STANDARD.decode(words(&state["encryption_key"])).ok().filter(|k| k.len() == 256)?;
    Some(Agreed { outgoing, key: Bytes(key), version, more: words(&state["custom_parameters"]).into(), direct: is(&state["allow_p2p"]), relays: relays(list(&state["servers"])), connect: CONNECT, quiet: QUIET })
}

/// Both sides know Telegram's own relays by their place in the same order.
fn relays(servers: &[Value]) -> Vec<Relay> {
    let own = |s: &Value| kind(&s["type"]) == "callServerTypeTelegramReflector";
    let mut ids: Vec<i64> = servers.iter().filter(|s| own(s)).map(|s| int(&s["id"])).collect();
    ids.sort();
    ids.dedup();
    let mut all = vec![];
    for s in servers {
        let (sort, port) = (&s["type"], int(&s["port"]) as u16);
        for host in [words(&s["ip_address"]), words(&s["ipv6_address"])].into_iter().filter(|h| !h.is_empty()) {
            let mut add = |id, user: &str, password: &str, turn, tcp| all.push(Relay { id, host: host.into(), port, user: user.into(), password: password.into(), turn, tcp });
            if own(s) {
                let id = ids.binary_search(&int(&s["id"])).map_or(0, |i| i as u8 + 1);
                add(id, "reflector", &hex::encode(BASE64_STANDARD.decode(words(&sort["peer_tag"])).unwrap_or_default()), true, is(&sort["is_tcp"]));
                continue;
            }
            let (user, password) = (words(&sort["username"]), words(&sort["password"]));
            if is(&sort["supports_stun"]) { add(0, "", "", false, false); }
            if is(&sort["supports_turn"]) && !user.is_empty() && !password.is_empty() { add(0, user, password, true, false); }
        }
    }
    all
}
