//! Members and what they may do.

use serde_json::{Value, json};

use crate::client::Client;
use crate::error::Result;
use crate::model::RoomRecord;
use crate::{api, timeline};

/// Fetches a room's whole member list, once: encrypting for it needs everyone.
type Pending = futures_util::future::Shared<futures_util::future::LocalBoxFuture<'static, std::result::Result<std::rc::Rc<Value>, String>>>;
thread_local! {
    static FETCHING: std::cell::RefCell<std::collections::HashMap<String, Pending>> = std::cell::RefCell::new(Default::default());
}

pub async fn ensure_synced(c: &Client, room: &str) -> Result<()> {
    use futures_util::FutureExt;
    if c.with_room(room, |r| r.rec.members_synced).unwrap_or(true) {
        return Ok(());
    }
    // One fetch for everyone who asks meanwhile.
    let fut = FETCHING.with(|m| {
        m.borrow_mut()
            .entry(room.to_owned())
            .or_insert_with(|| {
                let (c, room) = (c.clone(), room.to_owned());
                async move {
                    c.api.get(&format!("/_matrix/client/v3/rooms/{}/members?not_membership=leave", api::encode(&room))).await.map(std::rc::Rc::new).map_err(|e| e.to_string())
                }
                .boxed_local()
                .shared()
            })
            .clone()
    });
    let got = fut.await;
    FETCHING.with(|m| m.borrow_mut().remove(room));
    let v = got.map_err(crate::error::Error::Network)?;
    c.with_room_mut(room, |r| {
        for e in v["chunk"].as_array().into_iter().flatten() {
            if let Some(k) = e["state_key"].as_str() {
                r.rec.set_state("m.room.member", k, e.to_string());
            }
        }
        r.rec.members_synced = true;
        r.dirty = true;
    });
    c.persist(crate::store::Batch::default(), false).await
}

/// Power levels: (users, users_default, events, events_default, state_default, and the rest).
pub struct Power {
    pl: Value,
    creators: Vec<String>,
}

impl Power {
    pub fn of(rec: &RoomRecord) -> Power {
        let pl = rec.state_content("m.room.power_levels", "").unwrap_or(Value::Null);
        let create = rec.state_event("m.room.create", "");
        let mut creators = Vec::new();
        if let Some(c) = &create {
            let version = c["content"]["room_version"].as_str().unwrap_or("1");
            let v12 = version.parse::<u32>().map(|n| n >= 12).unwrap_or(version == "org.matrix.hydra.11");
            if v12 {
                if let Some(s) = c["sender"].as_str() {
                    creators.push(s.to_owned());
                }
                for a in c["content"]["additional_creators"].as_array().into_iter().flatten() {
                    if let Some(a) = a.as_str() {
                        creators.push(a.to_owned());
                    }
                }
            } else if pl.is_null() {
                if let Some(s) = c["content"]["creator"].as_str().or(c["sender"].as_str()) {
                    creators.push(s.to_owned());
                }
            }
        }
        Power { pl, creators }
    }
    fn int(v: &Value) -> Option<i64> {
        v.as_i64().or_else(|| v.as_str().and_then(|s| s.parse().ok()))
    }
    pub fn user(&self, user: &str) -> i64 {
        if self.creators.iter().any(|c| c == user) {
            return if self.pl.is_null() { 100 } else { i64::MAX };
        }
        if self.pl.is_null() {
            return 0;
        }
        self.pl["users"].get(user).and_then(Self::int).unwrap_or_else(|| Self::int(&self.pl["users_default"]).unwrap_or(0))
    }
    fn field(&self, k: &str, default: i64) -> i64 {
        if self.pl.is_null() {
            return if k == "invite" || k == "events_default" { 0 } else { if self.pl.is_null() && k == "state_default" { 0 } else { default } };
        }
        Self::int(&self.pl[k]).unwrap_or(default)
    }
    pub fn event(&self, kind: &str, state: bool) -> i64 {
        if let Some(n) = self.pl["events"].get(kind).and_then(Self::int) {
            return n;
        }
        if state { self.field("state_default", 50) } else { self.field("events_default", 0) }
    }
    pub fn can(&self, user: &str, action: &str) -> bool {
        let need = match action {
            "invite" => self.field("invite", 0),
            "kick" => self.field("kick", 50),
            "ban" => self.field("ban", 50),
            "redact" => self.field("redact", 50),
            _ => 50,
        };
        self.user(user) >= need
    }
    pub fn can_send(&self, user: &str, kind: &str, state: bool) -> bool {
        self.user(user) >= self.event(kind, state)
    }
}

pub fn role(level: i64) -> &'static str {
    if level >= 100 {
        "admin"
    } else if level >= 50 {
        "moderator"
    } else {
        "user"
    }
}

pub async fn members(c: &Client, room: &str) -> Result<Value> {
    ensure_synced(c, room).await?;
    Ok(c
        .with_room(room, |r| {
            let power = Power::of(&r.rec);
            let list: Vec<Value> = r
                .rec
                .members()
                .filter(|(_, e)| e["content"]["membership"].as_str().is_some_and(|m| m != "leave"))
                .map(|(u, e)| {
                    let (name, avatar, ambiguous) = timeline::profile(&r.rec, u);
                    let level = power.user(u).min(100);
                    json!({
                        "userId": u, "displayName": name, "avatarUrl": avatar,
                        "membership": e["content"]["membership"], "powerLevel": level, "role": role(level), "ambiguous": ambiguous,
                    })
                })
                .collect();
            Value::Array(list)
        })
        .unwrap_or(Value::Array(vec![])))
}

pub fn permissions(c: &Client, room: &str) -> Value {
    c.with_room(room, |r| {
        let p = Power::of(&r.rec);
        let me = c.me.as_str();
        json!({
            "canSend": p.can_send(me, "m.room.message", false),
            "canRedactOther": p.can(me, "redact"),
            "canInvite": p.can(me, "invite"),
            "canKick": p.can(me, "kick"),
            "canBan": p.can(me, "ban"),
            "canPin": p.can_send(me, "m.room.pinned_events", true),
            "canStartCall": p.can_send(me, "org.matrix.msc3401.call.member", true) || p.can_send(me, "m.call.member", true),
            "canChangeName": p.can_send(me, "m.room.name", true),
            "canChangeTopic": p.can_send(me, "m.room.topic", true),
        })
    })
    .unwrap_or(Value::Null)
}
