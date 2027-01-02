//! What two engines of Signal say to each other before a call can go from phone to phone
use super::{Signal, hear::Head, whom};
use crate::carry::{Bytes, Part, Server};
use crate::net::{Called, Calling, Said};
use libsignal_service::proto::CallMessage;
use libsignal_service::proto::call_message::{Answer, Busy, Hangup, IceUpdate, Offer, hangup, offer};
use libsignal_service::protocol::{DeviceId, IdentityKeyStore, ProtocolAddress};
use std::rc::Rc;
use std::time::Duration;
use tokio::time::timeout;

const PATIENCE: Duration = Duration::from_secs(20); // until the phone is online

impl Signal {
    pub async fn call(self: &Rc<Self>, what: Calling) {
        match what {
            Calling::Ways => {
                let ask = async { Some(self.line_soon().await?.id().get_calling_relays().await) };
                let found = match timeout(PATIENCE, ask).await {
                    Ok(Some(Ok(found))) => found,
                    // Two phones in the same network find each other without.
                    Ok(Some(Err(e))) => { log::warn!("no servers for calls: {}", super::join::plain(&e)); vec![] }
                    _ => { log::warn!("no servers for calls in time"); vec![] }
                };
                let mut servers = vec![];
                for s in found {
                    let one = |host: String, urls| Server { user: s.username.clone(), password: s.password.clone(), host, urls };
                    if !s.urls_with_ips.is_empty() && let Some(host) = s.hostname.clone() { servers.push(one(host, s.urls_with_ips.clone())); }
                    if !s.urls.is_empty() { servers.push(one(String::new(), s.urls.clone())); }
                }
                self.voice.say(Said::Call(Called::Ways(servers)));
            }
            Calling::Tell { who, id, device, part } => {
                let sent = async { self.line_soon().await; match whom(&who) { Some(w) => { let at = self.stamp(); self.deliver_to(&w, message(id, device, part).into(), at, false).await.is_ok() } None => false } };
                let fine = timeout(PATIENCE, sent).await.unwrap_or(false);
                self.voice.say(Said::Call(Called::Told { id, fine }));
            }
            _ => {} // for Telegram
        }
    }

    async fn line_soon(&self) -> Option<Rc<super::line::Line>> {
        loop { if let Some(l) = self.line() { return Some(l); } tokio::time::sleep(Duration::from_millis(200)).await; }
    }

    /// One key of an account without the byte that says what kind it is, as the engines want it
    async fn keys_of(&self, who: &str) -> Option<(Bytes, Bytes)> {
        let address = ProtocolAddress::new(whom(who)?.service_id_string(), DeviceId::new(1).ok()?);
        let theirs = self.keys.get_identity(&address).await.ok()??;
        let mine = self.keys.get_identity_key_pair().await.ok()?;
        let plain = |k: &libsignal_service::protocol::PublicKey| Bytes(k.public_key_bytes().to_vec());
        Some((plain(theirs.public_key()), plain(mine.public_key())))
    }

    pub async fn hear_call(&self, head: &Head, m: CallMessage) -> Vec<Said> {
        if m.destination_device_id.is_some_and(|d| d != 1) { return vec![]; }
        let Some((theirs, mine)) = self.keys_of(&head.from).await else { return vec![] };
        let age = (crate::app::now_ms() as u64).saturating_sub(head.server) / 1000;
        parts(m).into_iter().map(|(id, part)| Said::Call(Called::Hear { who: head.from.clone(), id, device: head.device, part, theirs: theirs.clone(), mine: mine.clone(), age })).collect()
    }
}

fn message(id: u64, device: Option<u32>, part: Part) -> CallMessage {
    let mut m = CallMessage { destination_device_id: device, ..Default::default() };
    let id = Some(id);
    match part {
        Part::Offer { video, opaque } => m.offer = Some(Offer { id, r#type: Some(if video { offer::Type::OfferVideoCall } else { offer::Type::OfferAudioCall } as i32), opaque: Some(opaque.0) }),
        Part::Answer { opaque } => m.answer = Some(Answer { id, opaque: Some(opaque.0) }),
        Part::Ice(list) => m.ice_update = list.into_iter().map(|c| IceUpdate { id, opaque: Some(c.0) }).collect(),
        Part::Hangup { kind, device } => m.hangup = Some(Hangup { id, r#type: Some(kind), device_id: Some(device) }),
        Part::Busy => m.busy = Some(Busy { id }),
    }
    m
}

fn parts(m: CallMessage) -> Vec<(u64, Part)> {
    let mut all = vec![];
    if let Some(Offer { id: Some(id), r#type, opaque: Some(o) }) = m.offer { all.push((id, Part::Offer { video: r#type == Some(offer::Type::OfferVideoCall as i32), opaque: Bytes(o) })); }
    if let Some(Answer { id: Some(id), opaque: Some(o) }) = m.answer { all.push((id, Part::Answer { opaque: Bytes(o) })); }
    if let Some(id) = m.ice_update.first().and_then(|i| i.id) { all.push((id, Part::Ice(m.ice_update.into_iter().filter(|i| i.id == Some(id)).filter_map(|i| i.opaque.map(Bytes)).collect()))); }
    if let Some(Hangup { id: Some(id), r#type, device_id }) = m.hangup { all.push((id, Part::Hangup { kind: r#type.unwrap_or(hangup::Type::HangupNormal as i32), device: device_id.unwrap_or(0) })); }
    if let Some(Busy { id: Some(id) }) = m.busy { all.push((id, Part::Busy)); }
    all
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn what_goes_out_comes_in() {
        let b = |s: &str| Bytes(s.into());
        for part in [Part::Offer { video: true, opaque: b("o") }, Part::Offer { video: false, opaque: b("") }, Part::Answer { opaque: b("a") }, Part::Ice(vec![b("1"), b("2")]), Part::Hangup { kind: 4, device: 1 }, Part::Busy] {
            let m = message(u64::MAX - 1, Some(3), part.clone());
            assert_eq!(m.destination_device_id, Some(3));
            assert_eq!(parts(m), [(u64::MAX - 1, part)]);
        }
        assert!(parts(CallMessage::default()).is_empty());
    }
}
