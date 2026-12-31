//! The engine's own data: rooms and their events, in memory and as stored.

use std::collections::BTreeMap;
use std::rc::Rc;

use serde::{Deserialize, Serialize};
use serde_json::Value;

/// An event as stored: what the server sent, and what we made of it.
#[derive(Clone, Debug, Serialize, Deserialize)]
pub struct EvRecord {
    pub seq: i64,
    /// The event's JSON as received (for an encrypted one, the encrypted form).
    pub raw: String,
    /// Decrypted: the cleartext event's `type` and `content`.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub clear: Option<String>,
    /// Decrypted, but with a warning about its sender: (red?, reason).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub shield: Option<(bool, String)>,
    /// Not decrypted (yet): the Megolm session it needs, and why it failed.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub utd: Option<Utd>,
    /// Our transaction id, for an event this device sent.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub txn: Option<String>,
    /// Redacted after it arrived: the redaction event.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub redacted_by: Option<String>,
}

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct Utd {
    #[serde(default)]
    pub session_id: Option<String>,
    pub cause: String,
}

/// An event, parsed once, with its effective type and content (decrypted, redacted).
#[derive(Debug)]
pub struct Event {
    pub rec: EvRecord,
    pub event_id: String,
    pub sender: String,
    pub ts: u64,
    /// The event's type: the cleartext type for one we decrypted.
    pub kind: String,
    pub state_key: Option<String>,
    pub content: Value,
    pub unsigned: Value,
    pub encrypted: bool,
    pub redacted: bool,
    /// For state events: the content it replaced.
    pub prev_content: Option<Value>,
}

pub type Ev = Rc<Event>;

#[derive(Deserialize)]
struct Wire<'a> {
    #[serde(default)]
    event_id: Option<String>,
    #[serde(default)]
    sender: Option<String>,
    #[serde(default)]
    origin_server_ts: Option<u64>,
    #[serde(rename = "type", borrow)]
    kind: std::borrow::Cow<'a, str>,
    #[serde(default)]
    state_key: Option<String>,
    #[serde(default)]
    content: Value,
    #[serde(default)]
    unsigned: Value,
}

#[derive(Deserialize)]
struct ClearWire {
    #[serde(rename = "type")]
    kind: String,
    #[serde(default)]
    content: Value,
}

impl Event {
    pub fn parse(rec: EvRecord) -> Option<Event> {
        let w: Wire = serde_json::from_str(&rec.raw).ok()?;
        let encrypted = w.kind == "m.room.encrypted";
        let (mut kind, mut content) = (w.kind.into_owned(), w.content);
        if let Some(clear) = &rec.clear
            && let Ok(c) = serde_json::from_str::<ClearWire>(clear)
        {
            kind = c.kind;
            // The relation travels in the clear, outside the ciphertext.
            let mut clear = c.content;
            if clear.get("m.relates_to").is_none()
                && let Some(rel) = content.as_object_mut().and_then(|o| o.remove("m.relates_to"))
            {
                // Whoever sent it can have put anything there.
                if !clear.is_object() {
                    clear = serde_json::json!({});
                }
                clear["m.relates_to"] = rel;
            }
            content = clear;
        }
        let server_redacted = w.unsigned.get("redacted_because").is_some();
        let redacted = server_redacted || rec.redacted_by.is_some();
        if redacted {
            content = redact_content(&kind, &content);
        }
        let prev_content = w.unsigned.get("prev_content").cloned();
        Some(Event {
            event_id: w.event_id.unwrap_or_default(),
            sender: w.sender.unwrap_or_default(),
            ts: w.origin_server_ts.unwrap_or(0),
            state_key: w.state_key,
            unsigned: w.unsigned,
            kind,
            content,
            encrypted,
            redacted,
            prev_content,
            rec,
        })
    }

    pub fn is_state(&self) -> bool {
        self.state_key.is_some()
    }

    pub fn relates_to(&self) -> Option<(&str, &str)> {
        let r = self.content.get("m.relates_to")?;
        Some((r.get("rel_type")?.as_str()?, r.get("event_id")?.as_str()?))
    }

    /// The thread this event belongs to, if it's a reply in one.
    pub fn thread_root(&self) -> Option<&str> {
        match self.relates_to() {
            Some(("m.thread", root)) => Some(root),
            _ => None,
        }
    }

    pub fn reply_to(&self) -> Option<&str> {
        replied(&self.content)
    }

    pub fn txn_id(&self) -> Option<&str> {
        self.rec.txn.as_deref().or_else(|| self.unsigned.get("transaction_id").and_then(Value::as_str))
    }

    pub fn msgtype(&self) -> Option<&str> {
        self.content.get("msgtype").and_then(Value::as_str)
    }
}

/// What a redaction leaves of an event's content (the spec's rules, for the types that matter).
pub fn redact_content(kind: &str, content: &Value) -> Value {
    let keep: &[&str] = match kind {
        "m.room.member" => &["membership", "join_authorised_via_users_server"],
        "m.room.create" => &["creator", "room_version", "type", "predecessor", "additional_creators"],
        "m.room.join_rules" => &["join_rule", "allow"],
        "m.room.power_levels" => &["ban", "events", "events_default", "kick", "redact", "state_default", "users", "users_default", "invite"],
        "m.room.history_visibility" => &["history_visibility"],
        _ => &[],
    };
    let mut out = serde_json::Map::new();
    if let Some(obj) = content.as_object() {
        for k in keep {
            if let Some(v) = obj.get(*k) {
                out.insert((*k).to_owned(), v.clone());
            }
        }
    }
    Value::Object(out)
}

#[derive(Clone, Copy, Debug, Default, Serialize, Deserialize, PartialEq, Eq)]
pub enum Membership {
    #[default]
    Joined,
    Invited,
    Left,
    Knocked,
    Banned,
}

impl Membership {
    pub const ALL: [Membership; 5] = [Membership::Joined, Membership::Invited, Membership::Left, Membership::Knocked, Membership::Banned];
    pub fn from_str(s: &str) -> Self {
        match s {
            "invite" => Membership::Invited,
            "leave" => Membership::Left,
            "knock" => Membership::Knocked,
            "ban" => Membership::Banned,
            _ => Membership::Joined,
        }
    }
    pub fn as_protocol(self) -> &'static str {
        match self {
            Membership::Joined => "joined",
            Membership::Invited => "invited",
            Membership::Left => "left",
            Membership::Knocked => "knocked",
            Membership::Banned => "banned",
        }
    }
}

#[derive(Clone, Debug, Default, Serialize, Deserialize, PartialEq)]
pub struct Hero {
    pub user_id: String,
    #[serde(default)]
    pub displayname: Option<String>,
    #[serde(default)]
    pub avatar_url: Option<String>,
}

#[derive(Clone, Debug, Default, Serialize, Deserialize, PartialEq)]
pub struct Receipt {
    pub event_id: String,
    pub ts: u64,
    #[serde(default)]
    pub thread: Option<String>,
}

/// Somebody who gave no name goes by the first part of their id: "@mira:aza.network" is mira.
pub fn short_name(user: &str) -> &str {
    let name = user.strip_prefix('@').unwrap_or(user);
    name.split(':').next().filter(|n| !n.is_empty()).unwrap_or(user)
}

/// A name that says something.
pub fn given_name(content: &Value) -> Option<&str> {
    content["displayname"].as_str().filter(|n| !n.trim().is_empty())
}

/// What a chat's members are called there, as it's shown: the only place that decides. Where two who are in it go by one name, given or not,
/// each has their id behind it.
#[derive(Debug, Default)]
pub struct Names {
    pub by_user: std::collections::HashMap<String, Named>,
}

#[derive(Clone, Debug)]
pub struct Named {
    pub name: String,
    pub avatar: Option<String>,
    pub membership: String,
    /// The id is part of the name.
    pub ambiguous: bool,
}

impl Names {
    /// Their name, their picture, and whether another goes by the same name. Of somebody the chat doesn't know, what their id says.
    pub fn who(&self, user: &str) -> (Option<String>, Option<String>, bool) {
        match self.by_user.get(user) {
            Some(n) => (Some(n.name.clone()), n.avatar.clone(), n.ambiguous),
            None => (Some(short_name(user).to_owned()), None, false),
        }
    }
}

/// Worked out again when it doesn't read.
fn readable<'de, D: serde::Deserializer<'de>>(d: D) -> Result<Option<Rc<crate::room::Summary>>, D::Error> {
    Ok(Option::<Value>::deserialize(d)?.and_then(|v| serde_json::from_value(v).ok()).map(Rc::new))
}

/// A room, as stored (its events live apart, in the events store).
#[derive(Clone, Debug, Default, Serialize, Deserialize)]
pub struct RoomRecord {
    pub id: String,
    pub membership: Membership,
    #[serde(default)]
    pub server_name: Option<String>,
    #[serde(default)]
    pub server_avatar: Option<String>,
    #[serde(default)]
    pub heroes: Vec<Hero>,
    #[serde(default)]
    pub is_dm: bool,
    #[serde(default)]
    pub joined_count: u64,
    #[serde(default)]
    pub invited_count: u64,
    #[serde(default)]
    pub bump_stamp: u64,
    #[serde(default)]
    pub notification_count: u64,
    #[serde(default)]
    pub highlight_count: u64,
    /// State events by type, then state key: the event's JSON.
    #[serde(default)]
    pub state: BTreeMap<String, BTreeMap<String, String>>,
    /// An invite's stripped state.
    #[serde(default)]
    pub stripped: Vec<String>,
    /// Room account data by type (tags, fully read, marked unread).
    #[serde(default)]
    pub account_data: BTreeMap<String, Value>,
    /// Read receipts by user: (m.read or m.read.private, the newest), main timeline and unthreaded.
    #[serde(default)]
    pub receipts: BTreeMap<String, Receipt>,
    /// Its stored history: runs of events, oldest first, and the holes between them
    /// (`timeline::chunks`).
    #[serde(default)]
    pub chunks: Vec<crate::timeline::chunks::Chunk>,
    /// The whole member list has been fetched (and is kept current by the timeline since).
    #[serde(default)]
    pub members_synced: bool,
    /// Bumped by each change of the member list (not stored).
    #[serde(skip)]
    pub state_gen: u64,
    /// Bumped by each change of any state (not stored): what was drawn from older state is stale.
    #[serde(skip)]
    pub state_ver: u64,
    #[serde(skip)]
    pub names_cache: std::cell::RefCell<Option<(u64, std::sync::Arc<Names>)>>,
    /// The spaces list checks every room on each change. Parse creation state once.
    #[serde(skip)]
    pub space_cache: std::cell::Cell<Option<(u64, bool)>>,
    /// The room's summary as last shown, so a start-up shows the list before anything loads.
    #[serde(default, deserialize_with = "readable")]
    pub summary: Option<Rc<crate::room::Summary>>,
    /// The newest activity worth sorting by (ms), as last known.
    #[serde(default)]
    pub activity: u64,
}

impl RoomRecord {
    pub fn state_event(&self, kind: &str, key: &str) -> Option<Value> {
        self.state.get(kind)?.get(key).and_then(|s| serde_json::from_str(s).ok())
    }
    pub fn state_content(&self, kind: &str, key: &str) -> Option<Value> {
        let ev = self.state_event(kind, key)?;
        Some(ev.get("content").cloned().unwrap_or(Value::Null))
    }
    pub fn state_str(&self, kind: &str, key: &str, field: &str) -> Option<String> {
        self.state_content(kind, key)?.get(field)?.as_str().map(str::to_owned)
    }
    pub fn stripped_content(&self, kind: &str, key: &str) -> Option<Value> {
        self.stripped.iter().filter_map(|s| serde_json::from_str::<Value>(s).ok()).find(|e| {
            e.get("type").and_then(Value::as_str) == Some(kind) && e.get("state_key").and_then(Value::as_str).unwrap_or("") == key
        }).and_then(|e| e.get("content").cloned())
    }
    /// A state value, from the room's state or, for an invite, its stripped state.
    pub fn any_state(&self, kind: &str, key: &str) -> Option<Value> {
        self.state_content(kind, key).or_else(|| self.stripped_content(kind, key))
    }
    pub fn set_state(&mut self, kind: &str, key: &str, json: String) {
        if self.state.get(kind).and_then(|m| m.get(key)) == Some(&json) { return }
        self.state_ver += 1;
        if kind == "m.room.member" {
            self.state_gen += 1;
        }
        self.state.entry(kind.to_owned()).or_default().insert(key.to_owned(), json);
    }
    /// Every member's name and avatar, parsed once per change of the member list.
    pub fn names(&self) -> std::sync::Arc<Names> {
        if let Some((g, n)) = &*self.names_cache.borrow()
            && *g == self.state_gen
        {
            return n.clone();
        }
        let mut names = Names::default();
        let mut counts: std::collections::HashMap<String, usize> = Default::default();
        for (user, raw) in self.state.get("m.room.member").into_iter().flatten() {
            let Ok(e) = serde_json::from_str::<Value>(raw) else { continue };
            let c = &e["content"];
            let name = given_name(c).unwrap_or_else(|| short_name(user)).to_owned();
            let membership = c["membership"].as_str().unwrap_or("leave").to_owned();
            if membership == "join" {
                *counts.entry(name.clone()).or_default() += 1;
            }
            names.by_user.insert(user.clone(), Named { name, avatar: c["avatar_url"].as_str().map(str::to_owned), membership, ambiguous: false });
        }
        for (user, n) in &mut names.by_user {
            if counts.get(&n.name).copied().unwrap_or(0) > usize::from(n.membership == "join") {
                n.name = format!("{} ({user})", n.name);
                n.ambiguous = true;
            }
        }
        let n = std::sync::Arc::new(names);
        *self.names_cache.borrow_mut() = Some((self.state_gen, n.clone()));
        n
    }
    /// Whether it's encrypted, or nothing while its state isn't known.
    pub fn encryption(&self) -> Option<bool> {
        self.state.contains_key("m.room.create").then(|| self.is_encrypted())
    }
    pub fn is_encrypted(&self) -> bool {
        self.state_content("m.room.encryption", "").is_some()
    }
    pub fn is_space(&self) -> bool {
        if let Some((version, space)) = self.space_cache.get() && version == self.state_ver {
            return space;
        }
        let space = self.any_state("m.room.create", "").is_some_and(|c| c["type"] == "m.space");
        self.space_cache.set(Some((self.state_ver, space)));
        space
    }
    /// Members' state events, by user.
    pub fn members(&self) -> impl Iterator<Item = (&String, Value)> {
        self.state.get("m.room.member").into_iter().flat_map(|m| m.iter()).filter_map(|(k, v)| Some((k, serde_json::from_str::<Value>(v).ok()?)))
    }
    pub fn member_content(&self, user: &str) -> Option<Value> {
        self.state_content("m.room.member", user)
    }
    pub fn membership_of(&self, user: &str) -> Option<String> {
        self.member_content(user)?.get("membership")?.as_str().map(str::to_owned)
    }
}

/// What a message replies to. In a thread each names the one before it for apps without threads
/// (`is_falling_back`): that isn't a reply.
pub fn replied(content: &Value) -> Option<&str> {
    let r = content.get("m.relates_to")?;
    if r.get("rel_type").and_then(Value::as_str) == Some("m.thread") && r.get("is_falling_back").and_then(Value::as_bool) == Some(true) {
        return None;
    }
    r.get("m.in_reply_to")?.get("event_id")?.as_str()
}

#[test]
fn a_threads_fallback_is_no_reply() {
    let c = |falling| serde_json::json!({ "m.relates_to": { "rel_type": "m.thread", "event_id": "$root", "is_falling_back": falling, "m.in_reply_to": { "event_id": "$a" } } });
    assert_eq!(replied(&c(true)), None);
    assert_eq!(replied(&c(false)), Some("$a"));
}

#[cfg(test)]
#[test]
fn one_name_each_and_two_of_a_name_are_told_apart() {
    let mut rec = RoomRecord { id: "!0:x".into(), ..Default::default() };
    let mut there = |user: &str, name: Option<&str>, membership: &str| {
        let content = serde_json::json!({ "displayname": name, "membership": membership });
        rec.set_state("m.room.member", user, serde_json::json!({ "type": "m.room.member", "state_key": user, "content": content }).to_string());
    };
    there("@mira:a.org", Some("Mira"), "join");
    there("@other:b.org", Some("Mira"), "join");
    there("@jo:a.org", None, "join");
    there("@somebody:a.org", Some("jo"), "join");
    there("@sam:a.org", Some("  "), "join");
    there("@kim:a.org", Some(""), "leave");
    there("@was:a.org", Some("Mira"), "leave");
    let names = rec.names();
    let name = |user: &str| names.who(user).0.unwrap();
    assert_eq!(name("@mira:a.org"), "Mira (@mira:a.org)");
    assert_eq!(name("@other:b.org"), "Mira (@other:b.org)");
    assert_eq!((name("@jo:a.org"), name("@somebody:a.org")), ("jo (@jo:a.org)".into(), "jo (@somebody:a.org)".into()));
    assert_eq!((name("@sam:a.org"), name("@kim:a.org"), name("@never:c.org")), ("sam".into(), "kim".into(), "never".into()));
    assert_eq!(name("@was:a.org"), "Mira (@was:a.org)");
    assert!(names.who("@mira:a.org").2 && !names.who("@sam:a.org").2);
}
