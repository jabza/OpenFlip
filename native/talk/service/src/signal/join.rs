//! Joining with the phone's number. Signal sends a code to it, and sometimes wants to know
//! first that a person asks. Where the number had a PIN, that guards it for a while.
use super::{Me, Signal, servers};
use crate::net::{Joining, Said, Step, Trouble, Way};
use base64::Engine;
use libsignal_service::configuration::SignalServers;
use libsignal_service::libsignal_account_keys::{PinHash, SvrKey};
use libsignal_service::protocol::IdentityKeyPair;
use libsignal_service::provisioning::ProvisioningError;
use libsignal_service::push_service::{PushService, ServiceError};
use libsignal_service::websocket::account::{AccountAttributes, DeviceCapabilities};
use libsignal_service::websocket::registration::{AuthCredentials, RegistrationMethod, RegistrationSessionMetadataResponse as Session, VerificationTransport};
use libsignal_service::websocket::{SignalWebSocket, Unidentified};
use libsignal_service::zkgroup::profiles::ProfileKey;
use rand::Rng;
use std::rc::Rc;
use std::time::Duration;
use tokio::sync::mpsc::UnboundedReceiver;

pub enum Typed { Answer(Step, String), OtherWay }

const PATIENCE: Duration = Duration::from_secs(40);

/// The part of an answer that Signal's puzzle gives which the server wants
pub fn bare(solved: &str) -> &str { solved.strip_prefix("signalcaptcha://").unwrap_or(solved) }

/// What to tell the owner when something doesn't work
pub fn trouble(e: &ServiceError) -> Trouble {
    use ServiceError::*;
    match e {
        RateLimitExceeded { .. } | VerificationSessionRateLimited { .. } => Trouble::TooOften,
        DeprecatedVersion => Trouble::Outdated,
        InvalidPhoneNumber | ServerRejected | TokenNotAccepted(_) | ChallengeNotAccepted => Trouble::Wrong,
        UnhandledResponseCode { status, .. } if status.as_u16() == 499 => Trouble::Outdated,
        UnhandledResponseCode { status, .. } if status.as_u16() == 429 => Trouble::TooOften,
        UnhandledResponseCode { status, .. } if status.is_client_error() => Trouble::Wrong,
        VerificationDeliveryFailed(f) if f.permanent_failure => Trouble::Wrong,
        _ => Trouble::NoNetwork,
    }
}

/// A connection for what has no account yet. Solving a puzzle takes longer than it lives.
struct Stranger { ws: Option<SignalWebSocket<Unidentified>> }
impl Stranger {
    async fn ws(&mut self) -> Result<&mut SignalWebSocket<Unidentified>, ServiceError> {
        if self.ws.as_ref().is_none_or(|w| w.is_closed()) {
            let mut push = PushService::new(servers(), None, libsignal_service::USER_AGENT);
            self.ws = Some(soon(push.ws("/v1/websocket/", "/v1/keepalive", &[], None)).await?);
        }
        Ok(self.ws.as_mut().unwrap())
    }
}
async fn soon<T>(what: impl Future<Output = Result<T, ServiceError>>) -> Result<T, ServiceError> {
    tokio::time::timeout(PATIENCE, what).await.unwrap_or(Err(ServiceError::Timeout { reason: "no answer" }))
}

pub async fn join(s: Rc<Signal>, number: String, mut typed: UnboundedReceiver<Typed>) {
    if let Err(t) = go(&s, &number, &mut typed).await { s.voice.say(Said::Out(t)); }
}

async fn answer(typed: &mut UnboundedReceiver<Typed>, to: Step) -> Result<Option<String>, Trouble> {
    loop {
        match typed.recv().await {
            Some(Typed::Answer(step, words)) if step == to => return Ok(Some(words.trim().to_string())),
            Some(Typed::OtherWay) if to == Step::Code => return Ok(None),
            Some(_) => {}
            None => return Err(Trouble::Fine),
        }
    }
}

async fn go(s: &Rc<Signal>, number: &str, typed: &mut UnboundedReceiver<Typed>) -> Result<(), Trouble> {
    let step = |j: Joining| s.voice.say(Said::Joining(j));
    let fail = |e: ServiceError| { log::warn!("joining Signal: {}", plain(&e)); trouble(&e) };
    let mut net = Stranger { ws: None };
    let mut session = soon(net.ws().await.map_err(fail)?.create_verification_session(number, None, None, None)).await.map_err(fail)?;

    let mut wrong = Trouble::Fine;
    while !session.allowed_to_request_code {
        if session.requested_information.is_empty() { return Err(Trouble::TooOften); }
        step(Joining { step: Step::Human, trouble: wrong, ..Joining::default() });
        let solved = answer(typed, Step::Human).await?.unwrap_or_default();
        let token = bare(&solved);
        let id = session.id.clone();
        wrong = match soon(net.ws().await.map_err(fail)?.patch_verification_session(&id, None, None, None, Some(token), None)).await {
            Ok(next) => { session = next; Trouble::Wrong }
            Err(e) => match trouble(&e) { t @ (Trouble::Wrong | Trouble::NoNetwork | Trouble::TooOften) => t, t => return Err(t) },
        };
    }

    session = send_code(&mut net, &session.id, VerificationTransport::Sms).await.map_err(fail)?;
    let (mut way, mut wrong) = (Way::Text, Trouble::Fine);
    while !session.verified {
        let (other, wait) = if way == Way::Text { (Way::Call, session.next_call) } else { (Way::Text, session.next_sms) };
        step(Joining { step: Step::Code, trouble: wrong, way, other: if wait.is_some() { other } else { Way::None }, digits: 6, wait: wait.unwrap_or(0).max(0) as u64, ..Joining::default() });
        let code: Option<String> = answer(typed, Step::Code).await?.map(|c| c.chars().filter(char::is_ascii_digit).collect());
        let id = session.id.clone();
        let asked = match &code {
            Some(code) => soon(net.ws().await.map_err(fail)?.submit_verification_code(&id, code)).await,
            None => send_code(&mut net, &id, if other == Way::Call { VerificationTransport::Voice } else { VerificationTransport::Sms }).await,
        };
        wrong = match asked {
            Ok(next) => { session = next; if code.is_some() { Trouble::Wrong } else { way = other; Trouble::Fine } }
            Err(ServiceError::NoSuchSession) => return Err(Trouble::TooOften),
            Err(ServiceError::TokenNotAccepted(next) | ServiceError::RegistrationSessionConflict(next) | ServiceError::InvalidTransportMode(next)) => { session = next; Trouble::Wrong }
            Err(ServiceError::VerificationSessionRateLimited { session: next, .. }) => { session = next; Trouble::TooOften }
            Err(e) => trouble(&e),
        };
    }

    step(Joining { step: Step::FirstName, ..Joining::default() });
    let name = loop { if let Some(n) = answer(typed, Step::FirstName).await? && !n.is_empty() { break n.chars().take(26).collect::<String>() } };
    step(Joining::default());

    s.keys.forget().map_err(|e| { log::error!("{e}"); Trouble::NoNetwork })?;
    let (ids, mut lock) = (registrations(), None);
    for (keys, id) in [(&s.keys, ids.0), (&s.numbers, ids.1)] { keys.set_identity(&IdentityKeyPair::generate(&mut rand::rng()), id).map_err(|_| Trouble::NoNetwork)?; }
    let password = base64::engine::general_purpose::STANDARD_NO_PAD.encode(rand::random::<[u8; 18]>());
    let profile = ProfileKey::generate(rand::random());
    let account = loop {
        let about = attributes(ids, &profile, lock.clone());
        let (mut keys, mut numbers) = (s.keys.clone(), s.numbers.clone());
        let ws = net.ws().await.map_err(fail)?;
        let done = tokio::time::timeout(PATIENCE, ws.register_account(&mut rand::rng(), RegistrationMethod::SessionId(&session.id), None, about, &mut keys, &mut numbers, true, number, &password)).await;
        match done {
            Ok(Ok(account)) => break account,
            Ok(Err(ProvisioningError::ServiceError(ServiceError::Locked(l)))) => {
                let Some(with) = l.svr2_credentials else { return Err(Trouble::TooOften) };
                lock = Some(unlock(&step, typed, &with, if lock.is_some() { Trouble::Wrong } else { Trouble::Fine }).await?);
                step(Joining::default());
            }
            Ok(Err(ProvisioningError::ServiceError(e))) => return Err(fail(e)),
            Ok(Err(e)) => { log::warn!("joining Signal: {e}"); return Err(Trouble::NoNetwork); }
            Err(_) => return Err(Trouble::NoNetwork),
        }
    };
    let me = Me { aci: account.aci, pni: account.pni, number: account.number.unwrap_or_else(|| number.into()), password, profile: profile.get_bytes(), name, lock };
    s.set_me(Some(me.clone())).map_err(|e| { log::error!("{e}"); Trouble::NoNetwork })?;
    s.voice.say(s.joined(&me));
    s.nudge.notify_one();
    Ok(())
}

async fn send_code(net: &mut Stranger, id: &str, how: VerificationTransport) -> Result<Session, ServiceError> { soon(net.ws().await?.request_verification_code(id, "libsignal", how)).await }

/// Without what the server said, which may name somebody
pub fn plain(e: &ServiceError) -> String {
    match e { ServiceError::UnhandledResponseCode { status, .. } => format!("it said {status}"), e => format!("{e:?}").split(['(', '{', ' ']).next().unwrap_or("?").to_string() }
}

fn registrations() -> (u32, u32) { let mut r = rand::rng(); (r.random_range(1..=0x3ffc), r.random_range(1..=0x3ffc)) }

/// How this phone describes itself to the server
pub fn attributes(ids: (u32, u32), profile: &ProfileKey, lock: Option<String>) -> AccountAttributes {
    AccountAttributes {
        registration_id: ids.0, pni_registration_id: ids.1, fetches_messages: true, voice: true, video: true, name: None, registration_lock: lock, recovery_password: None,
        unidentified_access_key: Some(profile.derive_access_key().to_vec()), unrestricted_unidentified_access: false, discoverable_by_phone_number: true,
        capabilities: Some(DeviceCapabilities { storage: true, transfer: false, attachment_backfill: false, spqr: true, profiles_v2: false, username_change_sync_message: true }),
    }
}

/// The PIN opens a key that Signal keeps, and the key opens the number. Nobody learns the PIN.
async fn unlock(step: &impl Fn(Joining), typed: &mut UnboundedReceiver<Typed>, with: &AuthCredentials, mut wrong: Trouble) -> Result<String, Trouble> {
    loop {
        step(Joining { step: Step::LockPin, trouble: wrong, ..Joining::default() });
        let pin = answer(typed, Step::LockPin).await?.unwrap_or_default();
        step(Joining::default());
        wrong = match tokio::time::timeout(PATIENCE, restore(with, &pin)).await.unwrap_or(Err(Trouble::NoNetwork)) {
            Ok(key) => return Ok(hex::encode(SvrKey::new(key).derive_registration_lock())),
            Err(t @ (Trouble::Wrong | Trouble::NoNetwork)) => t,
            Err(t) => return Err(t),
        };
    }
}

async fn restore(with: &AuthCredentials, pin: &str) -> Result<[u8; 32], Trouble> {
    use libsignal_net::connect_state::{ConnectState, ConnectionResources, SUGGESTED_CONNECT_CONFIG};
    use libsignal_net::enclave::{AnyEnclaveEndpoint, IntoAttestedConnection};
    use libsignal_net::svr2::{Error, ops::do_restore};
    use libsignal_net_infra::{EnableDomainFronting, dns::DnsResolver, route::DirectOrProxyProvider, utils::no_network_change_events};
    let env = match servers() { SignalServers::Production => libsignal_net::env::PROD, SignalServers::Staging => libsignal_net::env::STAGING };
    let auth = libsignal_net::auth::Auth { username: with.username.clone(), password: with.password.clone() };
    let (state, quiet) = (ConnectState::new(SUGGESTED_CONNECT_CONFIG), no_network_change_events());
    let names = DnsResolver::new(&quiet);
    let pin = pin.to_string();
    for place in env.svr2.current_and_previous() {
        let group = place.params.raft_config.group_id;
        let salt = PinHash::make_salt(&with.username, group);
        let typed = pin.clone();
        let hash = tokio::task::spawn_blocking(move || PinHash::create(typed.as_bytes(), &salt)).await.ok().and_then(Result::ok).ok_or(Trouble::NoNetwork)?;
        let resources = ConnectionResources { connect_state: &state, dns_resolver: &names, network_change_event: &quiet, confirmation_header_name: None };
        let way = DirectOrProxyProvider::direct(place.enclave_websocket_provider(EnableDomainFronting::No));
        let line = libsignal_net::svr::SvrConnection::connect(resources, place.domain_config.connect.service, way, place.ws_config, &place.params, &auth).await;
        let mut line = match line { Ok(l) => l.into_labeled_connection().0, Err(e) => { log::warn!("Signal's keeper of PINs: {e}"); return Err(Trouble::NoNetwork) } };
        match do_restore(&mut line, &hash.access_key).await {
            Ok(r) => return r.data.try_into().ok().and_then(|d: [u8; 48]| hash.decode_master_key(&d)).ok_or(Trouble::Wrong),
            Err(Error::DataMissing) => {}
            Err(Error::RestoreFailed { tries_left: 0 } | Error::RateLimited(_)) => return Err(Trouble::TooOften),
            Err(Error::RestoreFailed { .. }) => return Err(Trouble::Wrong),
            Err(e) => { log::warn!("Signal's keeper of PINs: {e}"); return Err(Trouble::NoNetwork) }
        }
    }
    // Too many wrong ones, here or elsewhere. The number is free again once its phone was away for a week.
    Err(Trouble::TooOften)
}
