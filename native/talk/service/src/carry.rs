// What the service and the process that carries a call say to each other: one thing
// in each packet, as JSON. That process has the engines of both networks, and runs
// only while there is a call. What belongs to an account stays with the service.
use serde::{Deserialize, Serialize};

#[derive(Serialize, Deserialize, Clone, Debug, PartialEq)]
pub struct Server { pub user: String, pub password: String, pub host: String, pub urls: Vec<String> }

/// One of Telegram's ways between two phones
#[derive(Serialize, Deserialize, Clone, Debug, PartialEq)]
pub struct Relay { pub id: u8, pub host: String, pub port: u16, pub user: String, pub password: String, pub turn: bool, pub tcp: bool }

/// What two phones with Telegram agreed on. Connect and quiet are the seconds to wait for a
/// connection, and for a word once there is one.
#[derive(Serialize, Deserialize, Clone, Debug, PartialEq)]
pub struct Agreed {
    pub outgoing: bool, pub key: Bytes, pub version: String, pub more: String,
    pub direct: bool, pub relays: Vec<Relay>, pub connect: f64, pub quiet: f64,
}

/// A part of the talk between two engines of Signal
#[derive(Serialize, Deserialize, Clone, Debug, PartialEq)]
pub enum Part {
    Offer { video: bool, opaque: Bytes },
    Answer { opaque: Bytes },
    Ice(Vec<Bytes>),
    /// Kind is that of CallMessage.Hangup, and device the one that it is about.
    Hangup { kind: i32, device: u32 },
    Busy,
}

/// The service says
#[derive(Serialize, Deserialize, Clone, Debug, PartialEq)]
pub enum Order {
    /// How to reach each other. Nothing goes out before this is known. Relayed: nobody learns the owner's address.
    Ways { servers: Vec<Server>, relayed: bool, little: bool },
    Dial { who: String, id: u64, video: bool },
    /// From the other side. The keys are those of the two accounts, to prove that nobody sits between.
    Hear { who: String, id: u64, device: u32, part: Part, theirs: Bytes, mine: Bytes, age: u64 },
    /// What was last told got there, or didn't.
    Told { id: u64, fine: bool },
    PickUp,
    HangUp,
    /// For Telegram, where the service has done all that before
    Begin { agreed: Agreed, little: bool },
    /// From the other side's engine
    Signal(Bytes),
    Mute(bool),
    Camera(bool),
    /// Whether the owner should hear it ring on the other side
    Rings(bool),
}

/// That process says
#[derive(Serialize, Deserialize, Clone, Debug, PartialEq)]
pub enum Word {
    /// To be sent to the other side, to all of its devices if none is named
    Tell { who: String, id: u64, device: Option<u32>, part: Part },
    /// For the other side's engine
    Signal(Bytes),
    /// Somebody calls, and the connection is there.
    Rings { video: bool },
    /// It rings on the other side.
    RingsThere,
    Talks,
    LostTouch,
    Over(Over),
    /// The other side's
    Camera(bool),
    Mute(bool),
    /// The phone's own is on, or it can't be.
    OwnCamera(bool),
    /// A picture is in this third of the memory that came with Screen.
    Shown { own: bool, w: usize, h: usize, slot: usize },
    Screen { own: bool },
}
#[derive(Serialize, Deserialize, Clone, Copy, Debug, PartialEq)]
pub enum Over { HungUp, Busy, Declined, Unanswered, NotAllowed, Failed }

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Bytes(pub Vec<u8>);
impl Serialize for Bytes { fn serialize<S: serde::Serializer>(&self, s: S) -> Result<S::Ok, S::Error> { s.serialize_str(&hex::encode(&self.0)) } }
impl<'a> Deserialize<'a> for Bytes {
    fn deserialize<D: serde::Deserializer<'a>>(d: D) -> Result<Bytes, D::Error> { hex::decode(String::deserialize(d)?).map(Bytes).map_err(serde::de::Error::custom) }
}
