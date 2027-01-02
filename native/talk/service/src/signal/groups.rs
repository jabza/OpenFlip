//! Groups. Signal keeps them sealed: whoever has a group's key can open its name and who is
//! in it, and the server only checks that a change comes from one who may make it.
use super::{Signal, hear::{Head, line as news_line}, key, line::Line, master, whom};
use crate::net::{Facts, Said};
use crate::read::{self, news};
use crate::store::New;
use libsignal_service::content::ContentBody;
use libsignal_service::groups_v2::{AccessControl, AccessRequired, Group, GroupChange, GroupChanges, GroupMemberCandidate, GroupOperations, Role, Timer, decrypt_group};
use libsignal_service::proto::group_change::{Actions, actions};
use libsignal_service::proto::{DataMessage, GroupContextV2};
use libsignal_service::protocol::ServiceId;
use libsignal_service::push_service::ServiceError;
use libsignal_service::zkgroup::groups::{GroupMasterKey, GroupSecretParams};
use prost::Message;
use rusqlite::params;
use serde::{Deserialize, Serialize};
use std::rc::Rc;
use std::time::Duration;
use tokio::time::timeout;

const SOON: Duration = Duration::from_secs(15);

/// A group as it was last seen
#[derive(Clone, Default, Debug, PartialEq, Serialize, Deserialize)]
pub struct Known {
    #[serde(skip)] pub id: String, #[serde(skip)] pub revision: u32,
    pub here: bool,                      // The owner is in it
    pub invited: bool, pub by_number: bool, // or may be, by the address of the account or of its number
    pub title: String, pub about: String, pub timer: i64,
    pub people: Vec<(String, bool)>,     // and whether each is an admin
    pub invited_too: Vec<String>,
    pub only_admins: (bool, bool, bool), // write, change its name, add somebody
}
impl Known {
    pub fn has(&self, who: &str) -> bool { self.people.iter().any(|p| p.0 == who) }
    pub fn admin(&self, who: &str) -> bool { self.people.iter().any(|p| p.0 == who && p.1) }

    pub fn of(g: &Group, me: &[String; 2]) -> Known {
        let admins = |a: Option<AccessRequired>| a == Some(AccessRequired::Administrator);
        let access = g.access_control.as_ref();
        Known {
            id: String::new(), revision: g.version,
            here: !g.terminated && g.members.iter().any(|m| me.contains(&key(&m.aci.into()))), invited: g.members_pending_profile_key.iter().any(|p| me.contains(&key(&p.address))),
            by_number: !g.members_pending_profile_key.iter().any(|p| key(&p.address) == me[0]),
            title: g.title.replace(['\n', '\r'], " "), about: read::words(g.description_text.as_deref().unwrap_or("")), timer: g.disappearing_messages_timer.as_ref().map_or(0, |t| t.duration as i64),
            people: g.members.iter().map(|m| (key(&m.aci.into()), m.role == Role::Administrator)).collect(),
            invited_too: g.members_pending_profile_key.iter().map(|p| key(&p.address)).filter(|k| !me.contains(k)).collect(),
            only_admins: (g.announcements_only, admins(access.map(|a| a.attributes)), admins(access.map(|a| a.members))),
        }
    }

    pub fn facts(&self, chat: &str, me: &str) -> Facts {
        let admin = self.admin(me);
        let may = |only: bool| self.here && (admin || !only);
        Facts {
            key: chat.into(), group: true, name: Some(self.title.clone()), about: Some(self.about.clone()), vanish: Some(self.timer), admin: Some(admin && self.here), closed: Some(!may(self.only_admins.0)),
            may_name: Some(may(self.only_admins.1)), may_add: Some(may(self.only_admins.2)), callable: Some(false),
            members: Some(self.people.iter().map(|(k, a)| (if k == me { String::new() } else { k.clone() }, *a)).collect()), ..Facts::default()
        }
    }
}

fn secrets(chat: &str) -> Option<GroupSecretParams> { Some(GroupSecretParams::derive_from_master_key(GroupMasterKey::new(master(chat)?))) }

/// What a change did, in lines for the chat
pub fn lines(c: &GroupChanges, me: &str) -> Vec<String> {
    let by = key(&c.editor.into());
    let name = |k: String| if k == me { "me".to_string() } else { k };
    let (mut added, mut all) = (vec![], vec![]);
    for change in &c.changes {
        use GroupChange::*;
        all.push(match change {
            NewMember(m) => { let who = key(&m.aci.into()); if who == by { news::of(news::JOINED, &[name(who)]) } else { added.push(name(who)); continue } }
            NewPendingMember(p) => { added.push(name(key(&p.address))); continue }
            DeleteMember(a) => { let who = key(&(*a).into()); if who == by { news::of(news::LEFT, &[name(who)]) } else { news::of(news::REMOVED, &[name(who)]) } }
            PromotePendingMember { .. } | PromotePendingPniAciMemberProfileKey(_) => news::of(news::JOINED, &[name(by.clone())]),
            PromoteRequestingMember { aci, .. } => { added.push(name(key(&(*aci).into()))); continue }
            Title(t) => news::of(news::NAMED, &[t.replace('\n', " ")]),
            Avatar(_) => news::of(news::PHOTO, &[]),
            Description(_) => news::of(news::ABOUT, &[]),
            Timer(t) => news::of(news::VANISH, &[t.as_ref().map_or(0, |t| t.duration).to_string()]),
            AnnouncementOnly(on) => news::of(if *on { news::CLOSED } else { news::OPENED }, &[]),
            _ => continue,
        });
    }
    if !added.is_empty() { all.insert(0, news::of(news::ADDED, &added)); }
    all
}

/// A change that came with a message
pub fn told(chat: &str, change: &[u8], me: &str, head: &Head) -> Vec<New> {
    let Some(secrets) = secrets(chat) else { return vec![] };
    let changes = libsignal_service::proto::GroupChange::decode(change).ok().and_then(|c| GroupOperations::new(secrets).decrypt_group_change(c).ok());
    let Some(changes) = changes else { return vec![] };
    let by = key(&changes.editor.into());
    lines(&changes, me).into_iter().enumerate().map(|(i, t)| news_line(format!("{}/news{i}", head.at), if by == me { "" } else { &by }, head.server, t)).collect()
}

impl Signal {
    pub fn group(&self, chat: &str) -> Option<Known> {
        let (id, revision, state) = self.keys.db().query_row("SELECT id, revision, state FROM grp WHERE key = ?", [chat], |r| Ok((r.get::<_, String>(0)?, r.get::<_, u32>(1)?, r.get::<_, String>(2)?))).ok()?;
        Some(Known { id, revision, ..serde_json::from_str(&state).ok()? })
    }
    pub fn group_called(&self, id: &[u8]) -> Option<String> { self.keys.db().query_row("SELECT key FROM grp WHERE id = ?", [hex::encode(id)], |r| r.get(0)).ok() }

    /// Everybody in a chat but the owner
    pub fn members(&self, chat: &str) -> Vec<String> {
        if !chat.starts_with("g:") { return vec![chat.into()]; }
        self.group(chat).filter(|g| g.here).map(|g| g.people.into_iter().map(|p| p.0).filter(|p| !self.is_me(p)).collect()).unwrap_or_default()
    }

    /// Makes sure that a group is known as it is at this revision.
    pub async fn know_group(self: &Rc<Self>, chat: &str, revision: u32, force: Option<()>) -> Option<Said> {
        let known = self.group(chat);
        if force.is_none() && known.as_ref().is_some_and(|k| k.revision >= revision && self.met.borrow().contains(chat)) { return None; }
        let (line, me) = (self.line(), self.me()?);
        let me = [key(&me.aci().into()), key(&me.pni().into())];
        if known.as_ref().is_some_and(|k| k.revision >= revision) && force.is_none() { self.met.borrow_mut().insert(chat.into()); return known.map(|k| Said::Chat(Box::new(k.facts(chat, &me[0])))); }
        let line = line.filter(|l| force.is_some() || !l.lost.borrow().contains(chat))?;
        let found = match timeout(SOON, self.load_group(&line, chat)).await {
            Ok(Ok(g)) => g,
            Ok(Err(ServiceError::Unauthorized | ServiceError::NotFoundError)) => {
                // Somebody took the owner out.
                let mut k = known?;
                (k.here, k.invited) = (false, false);
                k.people.retain(|p| !me.contains(&p.0));
                self.keep_group(chat, &k);
                return Some(Said::Chat(Box::new(k.facts(chat, &me[0]))));
            }
            other => {
                line.lost.borrow_mut().insert(chat.into());
                if let Ok(Err(e)) = other { log::warn!("a group: {}", super::join::plain(&e)); }
                return None;
            }
        };
        for m in &found.members { self.learn_profile(&key(&m.aci.into()), Some(&m.profile_key.get_bytes().to_vec())); }
        let k = Known::of(&found, &me);
        self.keep_group(chat, &k);
        self.met.borrow_mut().insert(chat.into());
        Some(Said::Chat(Box::new(k.facts(chat, &me[0]))))
    }

    fn keep_group(&self, chat: &str, k: &Known) {
        let Some(id) = secrets(chat).map(|s| hex::encode(s.get_group_identifier())) else { return };
        if let Err(e) = self.keys.db().execute("INSERT OR REPLACE INTO grp(key, id, revision, state) VALUES(?, ?, ?, ?)", params![chat, id, k.revision, serde_json::to_string(k).unwrap_or_default()]) { log::error!("{e}"); }
    }

    async fn load_group(&self, line: &Rc<Line>, chat: &str) -> Result<Group, ServiceError> {
        let key = master(chat).ok_or(ServiceError::GroupsV2Error)?;
        let mut groups = line.groups.lock().await;
        if groups.is_none() { *groups = self.group_line(line, line.open().await?); }
        let sealed = groups.as_mut().ok_or(ServiceError::Unauthorized)?.fetch_encrypted_group(&mut rand::rng(), &key).await?;
        decrypt_group(&key, sealed)
    }

    pub async fn look_at_group(self: &Rc<Self>, chat: &str) {
        if let Some(said) = self.know_group(chat, 0, Some(())).await { self.voice.say(said); }
        let Some(k) = self.group(chat) else { return };
        for (who, _) in k.people.iter().filter(|p| !self.is_me(&p.0)) { self.wonder(who); }
        // Somebody invited the owner, who takes it by looking.
        if k.invited && !k.here && !self.accept(chat).await { log::info!("an invitation stays open"); }
    }

    async fn accept(self: &Rc<Self>, chat: &str) -> bool {
        let (Some((_, aci, profile)), Some(line)) = (self.own_profile(), self.line()) else { return false };
        self.change(chat, |ops, k, server| {
            let line = line.clone();
            async move {
                let credential = line.id().retrieve_expiring_profile_key_credential(&mut rand::rng(), aci, profile, &server).await?;
                let presentation = ops.create_member_presentation(&server, &credential);
                Ok(if k.by_number { Actions { promote_members_pending_pni_aci_profile_key: vec![actions::PromoteMemberPendingPniAciProfileKeyAction { presentation, ..Default::default() }], ..Actions::default() } }
                   else { Actions { promote_members_pending_profile_key: vec![actions::PromoteMemberPendingProfileKeyAction { presentation, ..Default::default() }], ..Actions::default() } })
            }
        }).await.is_ok()
    }

    /// Changes a group and tells everybody. When somebody else was faster, it tries again with what there is now.
    pub async fn change<F: Future<Output = Result<Actions, ServiceError>>>(self: &Rc<Self>, chat: &str, what: impl Fn(GroupOperations, Known, libsignal_service::zkgroup::ServerPublicParams) -> F) -> Result<(), ServiceError> {
        let key32 = master(chat).ok_or(ServiceError::GroupsV2Error)?;
        let server = libsignal_service::configuration::ServiceConfiguration::from(super::servers()).zkgroup_server_public_params;
        for _ in 0..3 {
            let (Some(line), Some(k), Some(secrets)) = (self.line(), self.group(chat), secrets(chat)) else { return Err(ServiceError::NotFoundError) };
            let mut wanted = what(GroupOperations::new(secrets), k.clone(), server.clone()).await?;
            wanted.version = k.revision + 1;
            let done = {
                let mut groups = line.groups.lock().await;
                if groups.is_none() { *groups = self.group_line(&line, line.open().await?); }
                timeout(SOON, groups.as_mut().ok_or(ServiceError::Unauthorized)?.modify_group(&mut rand::rng(), &key32, wanted)).await.unwrap_or(Err(ServiceError::Timeout { reason: "no answer" }))
            };
            match done {
                Ok(change) => { self.changed(chat, &k, change).await; return Ok(()); }
                Err(ServiceError::UnhandledResponseCode { status, .. }) if status.as_u16() == 409 => { if let Some(said) = self.know_group(chat, 0, Some(())).await { self.voice.say(said); } }
                Err(e) => return Err(e),
            }
        }
        Err(ServiceError::GroupsV2Error)
    }

    async fn changed(self: &Rc<Self>, chat: &str, was: &Known, change: libsignal_service::proto::GroupChange) {
        let bytes = change.encode_to_vec();
        let at = self.stamp();
        let me = self.me().map(|m| key(&m.aci().into())).unwrap_or_default();
        let head = Head { at, server: at, ..Head::default() };
        for n in told(chat, &bytes, &me, &head) { self.voice.say(Said::Message { chat: chat.into(), new: Box::new(n), old: false }); }
        if let Some(said) = self.know_group(chat, was.revision + 1, None).await { self.voice.say(said); }
        let now = self.group(chat).unwrap_or_default();
        let body = DataMessage { group_v2: Some(GroupContextV2 { master_key: master(chat).map(|k| k.to_vec()), revision: Some(was.revision + 1), group_change: Some(bytes) }), ..self.message(at) };
        // Those who were taken out are told as well.
        let mut all: Vec<String> = now.people.into_iter().chain(was.people.clone()).map(|p| p.0).chain(now.invited_too).filter(|w| !self.is_me(w)).collect();
        all.sort();
        all.dedup();
        for who in all.iter().filter_map(|w| whom(w)) { if self.deliver_to(&who, ContentBody::from(body.clone()), at, false).await.is_err() { log::info!("somebody doesn't know of a change yet"); } }
    }

    /// Whoever can't be added at once is invited.
    async fn candidate(&self, line: &Line, who: &str, server: &libsignal_service::zkgroup::ServerPublicParams) -> Option<GroupMemberCandidate> {
        let id = whom(who)?;
        let credential = match (&id, self.profile_of(who)) {
            (ServiceId::Aci(aci), Some(profile)) => line.id().retrieve_expiring_profile_key_credential(&mut rand::rng(), *aci, profile, server).await.ok(),
            _ => None,
        };
        Some(GroupMemberCandidate { service_id: id, credential })
    }

    pub async fn make_group(self: &Rc<Self>, name: &str, numbers: &[String]) -> Result<Option<String>, ()> {
        let (Some(line), Some((_, aci, profile))) = (self.line(), self.own_profile()) else { return Err(()) };
        let people: Vec<String> = self.find_all(numbers).await?.into_iter().flatten().filter(|w| !self.is_me(w)).collect();
        if people.is_empty() { return Ok(None); }
        let server = libsignal_service::configuration::ServiceConfiguration::from(super::servers()).zkgroup_server_public_params;
        let bad = |e: ServiceError| log::warn!("a new group: {}", super::join::plain(&e));
        let own = line.id().retrieve_expiring_profile_key_credential(&mut rand::rng(), aci, profile, &server).await.map_err(bad)?;
        let mut all = vec![];
        for who in &people { all.extend(self.candidate(&line, who, &server).await); }
        let key32: [u8; 32] = rand::random();
        let chat = format!("g:{}", hex::encode(key32));
        let access = AccessControl { attributes: AccessRequired::Member, members: AccessRequired::Member, add_from_invite_link: AccessRequired::Unsatisfiable, member_label: AccessRequired::Member };
        let ops = GroupOperations::new(secrets(&chat).ok_or(())?);
        let sealed = ops.encrypt_group_with_credentials(name, None, None::<&Timer>, Some(&access), &own, &all, &server, String::new(), &mut rand::rng()).map_err(|e| log::warn!("a new group: {e}"))?;
        {
            let mut groups = line.groups.lock().await;
            if groups.is_none() { *groups = self.group_line(&line, line.open().await.map_err(bad)?); }
            groups.as_mut().ok_or(())?.create_group(&mut rand::rng(), &key32, sealed).await.map_err(bad)?;
        }
        let said = self.know_group(&chat, 0, Some(())).await.ok_or(())?;
        self.voice.say(said);
        let at = self.stamp();
        self.voice.say(Said::Message { chat: chat.clone(), new: Box::new(news_line(at.to_string(), "", at, news::of(news::MADE, &[]))), old: false });
        let body = DataMessage { group_v2: self.context(&chat), ..self.message(at) };
        for who in people.iter().filter_map(|w| whom(w)) { if self.deliver_to(&who, ContentBody::from(body.clone()), at, false).await.is_err() { log::info!("somebody doesn't know of the group yet"); } }
        Ok(Some(chat))
    }

    /// Which group a message is for
    pub fn context(&self, chat: &str) -> Option<GroupContextV2> { let k = self.group(chat)?; Some(GroupContextV2 { master_key: master(chat).map(|k| k.to_vec()), revision: Some(k.revision), group_change: None }) }

    pub async fn add_to(self: &Rc<Self>, chat: &str, number: &str) -> Result<(), ServiceError> {
        let found = self.find(number).await.map_err(|_| ServiceError::Timeout { reason: "no answer" })?;
        let (Some(who), Some(me)) = (found, self.me()) else { return Err(ServiceError::NotFoundError) };
        self.change(chat, |ops, k, server| {
            let (s, who, me) = (self.clone(), who.clone(), me.clone());
            async move {
                if k.has(&who) { return Err(ServiceError::NotFoundError); }
                let line = s.line().ok_or(ServiceError::Timeout { reason: "offline" })?;
                let c = s.candidate(&line, &who, &server).await.ok_or(ServiceError::NotFoundError)?;
                Ok(match c.credential {
                    Some(credential) => Actions { add_members: vec![ops.build_add_member_action_with_credential(&credential, Role::Default, &server)], ..Actions::default() },
                    None => Actions { add_members_pending_profile_key: vec![ops.build_add_pending_member_action(c.service_id, me.aci(), Role::Default)?], ..Actions::default() },
                })
            }
        }).await
    }

    /// Takes somebody out, or lets the owner go
    pub async fn remove_from(self: &Rc<Self>, chat: &str, who: &str) -> Result<(), ServiceError> {
        self.change(chat, |ops, k, _| {
            let who = whom(who);
            async move {
                let who = who.ok_or(ServiceError::NotFoundError)?;
                if !k.has(&key(&who)) { return Ok(Actions { delete_members_pending_profile_key: vec![ops.build_remove_pending_member_action(who)?], ..Actions::default() }); }
                let ServiceId::Aci(aci) = who else { return Err(ServiceError::NotFoundError) };
                // A group without an admin could never be changed again.
                let admins: Vec<&String> = k.people.iter().filter(|p| p.1).map(|p| &p.0).collect();
                let next = if admins == [&key(&who)] { k.people.iter().find(|p| p.0 != key(&who)).and_then(|p| match whom(&p.0)? { ServiceId::Aci(a) => Some(a), _ => None }) } else { None };
                let roles = next.map(|a| ops.build_modify_member_role_action(a, Role::Administrator)).transpose()?.into_iter().collect();
                Ok(Actions { delete_members: vec![ops.build_remove_member_action(aci)?], modify_member_roles: roles, ..Actions::default() })
            }
        }).await
    }
}
