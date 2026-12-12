//! What the UI shows of a room: its events as `TItem`s (protocol.ts), and the ops between one
//! showing and the next.
//!
//! A room's events are folded together first (edits onto what they edit, reactions and poll
//! votes onto what they're on, thread replies into their root's summary), then turned into
//! items, with day dividers, the "New" marker and the room's start between them. Each item keeps
//! its id for good: a message sent here is `txn:<id>` from its local echo onwards, so the row
//! the UI drew for it is the row it keeps.

mod projection;
pub use projection::{Projection, items};
pub mod chunks;
pub mod diff;
pub mod paginate;
pub mod relations;
pub mod send;

use std::borrow::Cow;
use std::collections::{BTreeMap, HashMap};

use serde_json::{Map, Value, json};

use crate::client::{Client, Inner, RoomState, View, ViewKind};
use diff::Item;
use crate::model::{Ev, Event, RoomRecord};

/// Event types that never show as a row of their own.
pub fn folded(kind: &str) -> bool {
    matches!(
        kind,
        "m.reaction"
            | "m.room.redaction"
            | "m.poll.response"
            | "org.matrix.msc3381.poll.response"
            | "m.poll.end"
            | "org.matrix.msc3381.poll.end"
            | "org.matrix.msc3401.call.member"
            | "m.call.member"
            | "m.call.candidates"
            | "m.call.answer"
            | "m.call.hangup"
            | "m.call.select_answer"
            | "m.call.negotiate"
            | "m.call.reject"
            | "m.key.verification.ready"
            | "m.key.verification.start"
            | "m.key.verification.accept"
            | "m.key.verification.key"
            | "m.key.verification.mac"
            | "m.key.verification.cancel"
            | "m.key.verification.done"
            | "m.room.server_acl"
            | "im.vector.modular.widgets"
            | "io.element.widgets.layout"
            | "m.room.third_party_invite"
    )
}

pub fn is_edit(ev: &Event) -> bool {
    matches!(ev.relates_to(), Some(("m.replace", _)))
}

/// Whether an event shows as a row: not folded into another, not an edit, a type we can show.
pub fn shown(ev: &Event) -> bool {
    if folded(&ev.kind) || is_edit(ev) {
        return false;
    }
    if ev.encrypted && ev.rec.clear.is_none() {
        return true; // an undecryptable message
    }
    if ev.is_state() {
        return true;
    }
    matches!(
        ev.kind.as_str(),
        "m.room.message" | "m.sticker" | "m.poll.start" | "org.matrix.msc3381.poll.start" | "m.call.invite" | "m.rtc.notification" | "org.matrix.msc4075.rtc.notification" | "m.room.encrypted"
    )
}

/// A member's name, avatar, and whether another member goes by the same name.
pub fn profile(rec: &RoomRecord, user: &str) -> (Option<String>, Option<String>, bool) {
    let names = rec.names();
    match names.by_user.get(user) {
        Some((name, avatar, membership)) => {
            let others = names.counts.get(name.as_deref().unwrap_or("\u{0}")).copied().unwrap_or(0) - usize::from(membership == "join" && name.is_some());
            (name.clone(), avatar.clone(), name.is_some() && others > 0)
        }
        None => {
            let m = rec.stripped_content("m.room.member", user);
            let name = m.as_ref().and_then(|m| m.get("displayname").and_then(Value::as_str)).filter(|s| !s.trim().is_empty()).map(str::to_owned);
            let avatar = m.as_ref().and_then(|m| m.get("avatar_url").and_then(Value::as_str)).map(str::to_owned);
            (name, avatar, false)
        }
    }
}

pub fn display_name(rec: &RoomRecord, user: &str) -> String {
    profile(rec, user).0.unwrap_or_else(|| user.to_owned())
}

fn html_of(c: &Value) -> Option<String> {
    if c.get("format").and_then(Value::as_str) == Some("org.matrix.custom.html") {
        c.get("formatted_body").and_then(Value::as_str).map(str::to_owned)
    } else {
        None
    }
}

/// A reply's body without the quote older clients put before it.
fn strip_reply_fallback(body: &str) -> String {
    if !body.starts_with("> ") {
        return body.to_owned();
    }
    let mut lines = body.lines().skip_while(|l| l.starts_with('>'));
    let mut out: Vec<&str> = Vec::new();
    if let Some(first) = lines.next()
        && !first.is_empty()
    {
        out.push(first);
    }
    out.extend(lines);
    out.join("\n")
}

fn strip_mx_reply(html: &str) -> String {
    match (html.find("<mx-reply>"), html.find("</mx-reply>")) {
        (Some(a), Some(b)) if b > a => format!("{}{}", &html[..a], &html[b + "</mx-reply>".len()..]),
        _ => html.to_owned(),
    }
}

fn media_ref(c: &Value) -> Option<String> {
    if let Some(file) = c.get("file") {
        return Some(json!({ "file": file }).to_string());
    }
    c.get("url").and_then(Value::as_str).map(|u| json!({ "url": u }).to_string())
}

fn thumb_ref(info: &Value) -> Option<String> {
    if let Some(file) = info.get("thumbnail_file") {
        return Some(json!({ "file": file }).to_string());
    }
    info.get("thumbnail_url").and_then(Value::as_str).map(|u| json!({ "url": u }).to_string())
}

fn num(v: Option<&Value>) -> Option<u64> {
    v.and_then(|v| v.as_u64().or_else(|| v.as_f64().map(|f| f as u64)))
}

fn media_info(c: &Value) -> Value {
    let info = c.get("info").cloned().unwrap_or(Value::Null);
    let mut m = Map::new();
    m.insert("source".into(), media_ref(c).map(Value::from).unwrap_or(Value::Null));
    if let Some(t) = thumb_ref(&info) {
        m.insert("thumbnail".into(), t.into());
    }
    if let Some(v) = info.get("mimetype").and_then(Value::as_str) {
        m.insert("mimetype".into(), v.into());
    }
    if let Some(v) = num(info.get("size")) {
        m.insert("size".into(), v.into());
    }
    if let Some(v) = num(info.get("w")) {
        m.insert("width".into(), v.into());
    }
    if let Some(v) = num(info.get("h")) {
        m.insert("height".into(), v.into());
    }
    if let Some(v) = info.get("xyz.amorgan.blurhash").or_else(|| info.get("blurhash")).and_then(Value::as_str) {
        m.insert("blurhash".into(), v.into());
    }
    if let Some(v) = num(info.get("duration")) {
        m.insert("durationMs".into(), v.into());
    }
    if let Some(v) = info.get("is_animated").and_then(Value::as_bool) {
        m.insert("animated".into(), v.into());
    }
    Value::Object(m)
}

fn mentions_of(c: &Value) -> Option<Value> {
    let ids = c.get("m.mentions")?.get("user_ids")?.as_array()?;
    Some(Value::Array(ids.clone()))
}

/// A message's content (`m.room.message`), as `TContent`.
fn message_content(c: &Value, is_reply: bool) -> Value {
    let msgtype = c.get("msgtype").and_then(Value::as_str).unwrap_or("m.text");
    let body = c.get("body").and_then(Value::as_str).unwrap_or_default();
    let filename = c.get("filename").and_then(Value::as_str);
    match msgtype {
        "m.image" | "m.video" | "m.audio" | "m.file" => {
            let voice = c.get("org.matrix.msc3245.voice").is_some() || c.get("m.voice").is_some();
            let kind = match msgtype {
                "m.image" => "image",
                "m.video" => "video",
                "m.audio" if voice => "voice",
                "m.audio" => "audio",
                _ => "file",
            };
            // A body that differs from the file's name is its caption.
            let (filename, caption) = match filename {
                Some(f) if f != body => (f.to_owned(), Some(body.to_owned())),
                _ => (body.to_owned(), None),
            };
            let mut out = json!({ "type": "media", "kind": kind, "filename": filename, "media": media_info(c) });
            if let Some(cap) = caption {
                out["caption"] = cap.into();
                if let Some(h) = html_of(c) {
                    out["captionHtml"] = h.into();
                }
            }
            if let Some(w) = c.get("org.matrix.msc1767.audio").or_else(|| c.get("m.audio_details")).and_then(|a| a.get("waveform")) {
                out["waveform"] = w.clone();
            }
            if out["media"].get("durationMs").is_none()
                && let Some(d) = c.get("org.matrix.msc1767.audio").and_then(|a| num(a.get("duration")))
            {
                out["media"]["durationMs"] = d.into();
            }
            out
        }
        "m.location" => json!({ "type": "location", "body": body, "geoUri": c.get("geo_uri").and_then(Value::as_str).unwrap_or_default() }),
        _ => {
            let kind = match msgtype {
                "m.notice" => "notice",
                "m.emote" => "emote",
                _ => "text",
            };
            let body = if is_reply { strip_reply_fallback(body) } else { body.to_owned() };
            let mut out = json!({ "type": "text", "kind": kind, "body": body });
            if let Some(h) = html_of(c) {
                out["html"] = (if is_reply { strip_mx_reply(&h) } else { h }).into();
            }
            if let Some(m) = mentions_of(c) {
                out["mentions"] = m;
            }
            out
        }
    }
}

fn membership_text(ev: &Event, rec: &RoomRecord) -> (String, bool) {
    let target = ev.state_key.clone().unwrap_or_default();
    let now = ev.content.get("membership").and_then(Value::as_str).unwrap_or("leave");
    let prev = ev.prev_content.as_ref().and_then(|p| p.get("membership").and_then(Value::as_str)).unwrap_or("leave");
    let name = ev.content.get("displayname").and_then(Value::as_str).map(str::to_owned).or_else(|| ev.prev_content.as_ref().and_then(|p| p["displayname"].as_str().map(str::to_owned))).unwrap_or_else(|| target.clone());
    let reason = ev.content.get("reason").and_then(Value::as_str).map(|r| format!(": {r}")).unwrap_or_default();
    let by_self = ev.sender == target;
    if now == "join" && prev == "join" {
        let (dn, pdn) = (ev.content["displayname"].as_str(), ev.prev_content.as_ref().and_then(|p| p["displayname"].as_str()));
        if dn != pdn {
            return match (dn, pdn) {
                (None, Some(p)) => (format!("{p} removed their display name"), true),
                (Some(d), None) => (format!("{} set their name to {d}", target), true),
                (Some(d), Some(p)) => (format!("{p} is now {d}"), true),
                _ => (format!("{name} changed their name"), true),
            };
        }
        return (format!("{name} changed their avatar"), true);
    }
    let verb = match (prev, now) {
        ("invite", "join") => "accepted an invite",
        (_, "join") => "joined",
        ("invite", "leave") if by_self => "declined an invite",
        ("invite", "leave") => "had their invite withdrawn",
        ("ban", "leave") => "was unbanned",
        ("knock", "leave") if by_self => "stopped asking to join",
        ("knock", "leave") => "was turned away",
        ("knock", "invite") => "was let in",
        (_, "leave") if by_self => "left",
        (_, "leave") => "was removed",
        ("join", "ban") => "was removed and banned",
        (_, "ban") => "was banned",
        (_, "invite") => "was invited",
        (_, "knock") => "asked to join",
        _ => "changed their membership",
    };
    let _ = rec;
    (format!("{name} {verb}{reason}"), true)
}

fn state_text(ev: &Event, who: &str) -> String {
    let c = &ev.content;
    match ev.kind.as_str() {
        "m.room.name" => match c.get("name").and_then(Value::as_str).filter(|s| !s.is_empty()) {
            Some(n) => format!("{who} renamed the room to “{n}”"),
            None => format!("{who} removed the room name"),
        },
        "m.room.topic" => match c.get("topic").and_then(Value::as_str).filter(|s| !s.is_empty()) {
            Some(t) => format!("{who} changed the topic to “{t}”"),
            None => format!("{who} removed the topic"),
        },
        "m.room.avatar" => format!("{who} changed the room avatar"),
        "m.room.create" => format!("{who} created the room"),
        "m.room.encryption" => format!("{who} turned on end-to-end encryption"),
        "m.room.join_rules" => format!("{who} changed who can join"),
        "m.room.history_visibility" => format!("{who} changed who can read history"),
        "m.room.power_levels" => format!("{who} changed permissions"),
        "m.room.pinned_events" => format!("{who} changed the pinned messages"),
        "m.room.canonical_alias" => format!("{who} changed the room address"),
        "m.room.tombstone" => format!("{who} upgraded this room"),
        "m.room.guest_access" => format!("{who} changed guest access"),
        "m.space.child" => format!("{who} changed the space's rooms"),
        "m.space.parent" => format!("{who} changed which spaces this room is in"),
        "im.ponies.room_emotes" => format!("{who} changed the chat’s emoji"),
        _ => format!("{who} changed the room settings"),
    }
}

/// Poll results, from the votes folded onto it.
fn poll_content(c: &Value, agg: Option<&Agg>, me: &str, ended: bool) -> Value {
    let p = c.get("m.poll").or_else(|| c.get("org.matrix.msc3381.poll.start")).cloned().unwrap_or(Value::Null);
    let text_of = |v: &Value| -> String {
        v.get("m.text")
            .and_then(|t| t.as_array().and_then(|a| a.first()).and_then(|f| f.get("body")).or(Some(t)))
            .and_then(Value::as_str)
            .or_else(|| v.get("org.matrix.msc1767.text").and_then(Value::as_str))
            .or_else(|| v.get("body").and_then(Value::as_str))
            .unwrap_or_default()
            .to_owned()
    };
    let question = p.get("question").map(text_of).unwrap_or_default();
    let max = num(p.get("max_selections")).unwrap_or(1).max(1);
    let answers = p.get("answers").and_then(Value::as_array).cloned().unwrap_or_default();
    let ids: Vec<String> = answers.iter().filter_map(|a| a.get("id").or_else(|| a.get("m.id")).and_then(Value::as_str).map(str::to_owned)).collect();
    let mut tally: HashMap<String, (u64, bool)> = HashMap::new();
    if let Some(a) = agg {
        for (user, picks) in &a.votes {
            let picks: Vec<&String> = picks.iter().filter(|p| ids.contains(p)).take(max as usize).collect();
            for p in picks {
                let e = tally.entry(p.clone()).or_default();
                e.0 += 1;
                e.1 |= user == me;
            }
        }
    }
    let answers: Vec<Value> = answers
        .iter()
        .filter_map(|a| {
            let id = a.get("id").or_else(|| a.get("m.id")).and_then(Value::as_str)?;
            let (votes, mine) = tally.get(id).cloned().unwrap_or_default();
            Some(json!({ "id": id, "text": text_of(a), "votes": votes, "mine": mine }))
        })
        .collect();
    json!({ "type": "poll", "question": question, "answers": answers, "ended": ended, "maxSelections": max })
}

/// What's folded onto one event.
#[derive(Default)]
pub struct Agg {
    /// The latest valid edit's new content.
    pub edit: Option<Value>,
    /// Reaction key → (sender, reaction ts) in arrival order.
    pub reactions: Vec<(String, Vec<String>)>,
    /// Each voter's latest answer ids.
    pub votes: BTreeMap<String, Vec<String>>,
    pub ended: bool,
    /// Thread replies (newest last).
    pub thread: Vec<Ev>,
}

/// Folds a room's events: edits, reactions, poll votes and thread replies, by target.
pub fn aggregate(events: &[Ev], extra: &[Ev]) -> HashMap<String, Agg> {
    let mut out: HashMap<String, Agg> = HashMap::new();
    let mut originals = None;
    for e in events.iter().chain(extra) {
        if e.redacted {
            continue;
        }
        let Some((rel, target)) = e.relates_to() else { continue };
        let a = out.entry(target.to_owned()).or_default();
        match rel {
            "m.replace" => {
                let originals = originals.get_or_insert_with(|| events.iter().chain(extra)
                    .map(|e| (e.event_id.as_str(), (e, None::<(u64, &str)>))).collect::<HashMap<_, _>>());
                let Some((original, latest)) = originals.get_mut(target) else { continue };
                if original.sender != e.sender || original.kind != e.kind || original.is_state() || e.is_state() || is_edit(original) {
                    continue;
                }
                // Matrix orders revisions by server timestamp, then by event ID for ties.
                let order = (e.ts, e.event_id.as_str());
                if let Some(nc) = e.content.get("m.new_content").filter(|v| v.is_object())
                    && latest.is_none_or(|prev| order > prev)
                {
                    *latest = Some(order);
                    a.edit = Some(nc.clone());
                }
            }
            "m.annotation" if e.kind == "m.reaction" => {
                let Some(key) = e.content["m.relates_to"]["key"].as_str() else { continue };
                match a.reactions.iter_mut().find(|(k, _)| k == key) {
                    Some((_, s)) => {
                        if !s.contains(&e.sender) {
                            s.push(e.sender.clone());
                        }
                    }
                    None => a.reactions.push((key.to_owned(), vec![e.sender.clone()])),
                }
            }
            "m.reference" if e.kind.ends_with("poll.response") => {
                let picks = e
                    .content
                    .get("m.selections")
                    .or_else(|| e.content.get("org.matrix.msc3381.poll.response").and_then(|r| r.get("answers")))
                    .and_then(Value::as_array)
                    .map(|a| a.iter().filter_map(|x| x.as_str().map(str::to_owned)).collect())
                    .unwrap_or_default();
                if !a.ended {
                    a.votes.insert(e.sender.clone(), picks);
                }
            }
            "m.reference" if e.kind.ends_with("poll.end") => {
                a.ended = true;
            }
            "m.thread" if !is_edit(e) => {
                a.thread.push(e.clone());
            }
            _ => {}
        }
    }
    out
}

/// One event's `TContent`.
pub fn content(rec: &RoomRecord, ev: &Event, agg: Option<&Agg>, me: &str) -> Value {
    let who = display_name(rec, &ev.sender);
    if ev.redacted {
        let reason = ev.unsigned.get("redacted_because").and_then(|r| r["content"]["reason"].as_str());
        return match reason {
            Some(r) => json!({ "type": "redacted", "reason": r }),
            None => json!({ "type": "redacted" }),
        };
    }
    if ev.encrypted && ev.rec.clear.is_none() {
        let cause = ev.rec.utd.as_ref().map(|u| u.cause.clone()).unwrap_or_else(|| "Unable to decrypt".into());
        return json!({ "type": "utd", "cause": cause });
    }
    let c = match agg.and_then(|a| a.edit.as_ref()) {
        Some(nc) => {
            let mut nc = nc.clone();
            if let (Some(o), Some(rel)) = (nc.as_object_mut(), ev.content.get("m.relates_to")) {
                o.insert("m.relates_to".into(), rel.clone());
            }
            nc
        }
        None => ev.content.clone(),
    };
    match ev.kind.as_str() {
        "m.room.message" => message_content(&c, ev.reply_to().is_some()),
        "m.sticker" => json!({
            "type": "media", "kind": "sticker",
            "filename": c.get("body").and_then(Value::as_str).unwrap_or("Sticker"),
            "media": media_info(&c),
        }),
        "m.poll.start" | "org.matrix.msc3381.poll.start" => poll_content(&c, agg, me, agg.is_some_and(|a| a.ended)),
        "m.call.invite" => json!({ "type": "call", "text": format!("{who} started a call"), "active": false }),
        "m.rtc.notification" | "org.matrix.msc4075.rtc.notification" => json!({ "type": "call", "text": format!("{who} started a call"), "active": rec_call_active(rec) }),
        "m.room.member" => {
            let (text, update) = membership_text(ev, rec);
            json!({ "type": "notice", "text": text, "userId": ev.state_key, "update": update })
        }
        _ if ev.is_state() => json!({ "type": "notice", "text": state_text(ev, &who), "update": true }),
        other => json!({ "type": "unsupported", "eventType": other }),
    }
}

pub fn rec_call_active(rec: &RoomRecord) -> bool {
    !call_participants(rec).is_empty()
}

pub fn call_participants(rec: &RoomRecord) -> Vec<String> {
    let mut out = Vec::new();
    for kind in ["org.matrix.msc3401.call.member", "m.call.member"] {
        let Some(m) = rec.state.get(kind) else { continue };
        for raw in m.values() {
            let Ok(e) = serde_json::from_str::<Value>(raw) else { continue };
            let c = &e["content"];
            let live = c.as_object().is_some_and(|o| !o.is_empty()) && c.get("memberships").is_none_or(|m| m.as_array().is_some_and(|a| !a.is_empty()));
            if live && let Some(s) = e["sender"].as_str() && !out.iter().any(|x| x == s) {
                out.push(s.to_owned());
            }
        }
    }
    out
}

/// The one-line text of a `TContent`, for the room list and reply quotes.
pub fn preview_of(t: &Value) -> String {
    let s = |k: &str| t.get(k).and_then(Value::as_str).unwrap_or_default().to_owned();
    match t["type"].as_str().unwrap_or_default() {
        "text" => {
            if t["kind"] == "emote" {
                format!("* {}", s("body"))
            } else {
                s("body")
            }
        }
        "media" => {
            let cap = s("caption");
            if !cap.is_empty() {
                return cap;
            }
            match t["kind"].as_str().unwrap_or_default() {
                "image" => "Photo".into(),
                "video" => "Video".into(),
                "audio" => "Audio".into(),
                "voice" => "Voice message".into(),
                "sticker" => "Sticker".into(),
                _ => s("filename"),
            }
        }
        "location" => "Location".into(),
        "poll" => s("question"),
        "redacted" => "Deleted".into(),
        "utd" => "Encrypted message".into(),
        "notice" | "call" => s("text"),
        _ => String::new(),
    }
}

pub fn thumb_of(t: &Value) -> Option<String> {
    if t["type"] != "media" || !matches!(t["kind"].as_str(), Some("image") | Some("video") | Some("sticker")) {
        return None;
    }
    t["media"]["thumbnail"].as_str().map(str::to_owned).or_else(|| if t["kind"] == "video" { None } else { t["media"]["source"].as_str().map(str::to_owned) })
}

/// The body is only emoji (a few of them): shown large.
pub fn only_emoji(body: &str) -> bool {
    let body = body.trim();
    if body.is_empty() || body.chars().count() > 32 {
        return false;
    }
    let mut any = false;
    for ch in body.chars() {
        let c = ch as u32;
        let emoji = matches!(c,
            0x1F000..=0x1FAFF | 0x2600..=0x27BF | 0x2300..=0x23FF | 0x2B00..=0x2BFF | 0x3030 | 0x303D | 0x3297 | 0x3299 | 0x00A9 | 0x00AE | 0x203C | 0x2049 | 0x2122 | 0x2139 | 0x2194..=0x21AA | 0x24C2 | 0x25AA..=0x25FE | 0x2934 | 0x2935 | 0xE0020..=0xE007F);
        let joiner = matches!(c, 0x200D | 0xFE0F | 0xFE0E | 0x20E3 | 0x1F3FB..=0x1F3FF) || (ch.is_ascii_digit() || ch == '#' || ch == '*') && body.contains('\u{20E3}');
        if emoji {
            any = true;
        } else if !joiner && !ch.is_whitespace() {
            return false;
        }
    }
    any
}

/// Local midnight of a timestamp's day, as an id.
fn day_of(ts: u64) -> (String, u64) {
    let (y, m, day, midnight) = crate::rt::local_day(ts);
    (format!("day:{y}-{m}-{day}"), midnight)
}

pub struct Ctx<'a> {
    pub c: &'a Inner,
    pub room: &'a RoomState,
    pub base: &'a [Ev],
    pub positions: &'a HashMap<String, usize>,
    pub agg: &'a HashMap<String, Agg>,
    pub ignored: &'a std::collections::BTreeSet<String>,
}

/// A compact view of another event (a reply's quote, a thread's latest reply).
pub fn embedded(cx: &Ctx, event_id: &str) -> Value {
    let ev = cx.positions.get(event_id).map(|&i| cx.base[i].clone()).or_else(|| cx.room.find(event_id).cloned()).or_else(|| cx.c.fetched.borrow().get(event_id).cloned().flatten());
    match ev {
        Some(e) => {
            let t = content(&cx.room.rec, &e, cx.agg.get(&e.event_id), &cx.c.me);
            let (name, _, _) = profile(&cx.room.rec, &e.sender);
            let mut v = json!({ "eventId": event_id, "senderId": e.sender, "preview": preview_of(&t), "state": "ready" });
            if let Some(n) = name {
                v["senderName"] = n.into();
            }
            if let Some(th) = thumb_of(&t) {
                v["thumb"] = th.into();
            }
            v
        }
        None => {
            let missing = cx.c.fetched.borrow().contains_key(event_id);
            json!({ "eventId": event_id, "preview": "", "state": if missing { "unavailable" } else { "pending" } })
        }
    }
}

pub fn event_item(cx: &Ctx, ev: &Event, read_by: Vec<(String, u64)>) -> Value {
    let me = &cx.c.me;
    let rec = &cx.room.rec;
    let agg = cx.agg.get(&ev.event_id);
    let t = content(rec, ev, agg, me);
    let (name, avatar, ambiguous) = profile(rec, &ev.sender);
    let id = match ev.txn_id() {
        Some(txn) if ev.sender == *me => format!("txn:{txn}"),
        _ => ev.event_id.clone(),
    };
    let kind = t["type"].as_str().unwrap_or_default().to_owned();
    let mut v = Map::new();
    v.insert("kind".into(), "event".into());
    v.insert("id".into(), id.into());
    v.insert("eventId".into(), ev.event_id.clone().into());
    if let Some(txn) = ev.txn_id() {
        v.insert("txnId".into(), txn.into());
    }
    v.insert("senderId".into(), ev.sender.clone().into());
    if let Some(n) = name {
        v.insert("senderName".into(), n.into());
    }
    if let Some(a) = avatar {
        v.insert("senderAvatar".into(), a.into());
    }
    if ambiguous {
        v.insert("nameAmbiguous".into(), true.into());
    }
    let own = ev.sender == *me;
    v.insert("isOwn".into(), own.into());
    v.insert("ts".into(), ev.ts.into());
    let jumbo = kind == "text" && t.get("html").is_none() && t["body"].as_str().is_some_and(only_emoji);
    v.insert("edited".into(), agg.is_some_and(|a| a.edit.is_some()).into());
    v.insert("editable".into(), (own && !ev.redacted && (kind == "text" || (kind == "media" && t["kind"] != "sticker"))).into());
    v.insert("canReply".into(), (!ev.is_state() && !ev.redacted).into());
    let reactions: Vec<Value> = agg
        .map(|a| {
            a.reactions
                .iter()
                .map(|(k, s)| {
                    let senders: Vec<&String> = s.iter().filter(|u| !cx.ignored.contains(*u)).collect();
                    json!({ "key": k, "count": senders.len(), "senders": senders, "mine": s.contains(me) })
                })
                .filter(|r| r["count"].as_u64().unwrap_or(0) > 0)
                .collect()
        })
        .unwrap_or_default();
    v.insert("reactions".into(), reactions.into());
    v.insert("readBy".into(), read_by.into_iter().map(|(u, ts)| json!({ "userId": u, "ts": ts })).collect::<Vec<_>>().into());
    if let Some(r) = ev.reply_to() {
        v.insert("replyTo".into(), embedded(cx, r));
    }
    if let Some(root) = ev.thread_root() {
        v.insert("threadRoot".into(), root.into());
    }
    if let Some(a) = agg
        && !a.thread.is_empty()
    {
        let latest = a.thread.last().map(|l| embedded(cx, &l.event_id));
        v.insert("thread".into(), json!({ "count": a.thread.len(), "latest": latest }));
    }
    if let Some((red, reason)) = &ev.rec.shield {
        v.insert("shield".into(), json!({ "level": if *red { "red" } else { "grey" }, "reason": reason }));
    }
    if jumbo {
        v.insert("jumbo".into(), true.into());
    }
    v.insert("isLocal".into(), false.into());
    v.insert("content".into(), t);
    Value::Object(v)
}

// Quotes are never memoized. Discover missing ones as we render, including on first open,
// instead of scanning every serialized row after every update.
fn fetch_quote(c: &Client, room: &str, item: &Value) {
    if item["replyTo"]["state"] == "pending" && let Some(id) = item["replyTo"]["eventId"].as_str() {
        relations::fetch_later(c, room, id);
    }
}

fn push_day(out: &mut Vec<Item>, days: &mut HashMap<String, usize>, day: &str, midnight: u64) {
    let n = days.entry(day.to_owned()).or_insert(0);
    *n += 1;
    let id = if *n == 1 { day.to_owned() } else { format!("{day}#{n}") };
    let json = json!({ "kind": "day", "id": id, "ts": midnight }).to_string();
    out.push(diff::item(id, json));
}

/// A new version of a view's items: versions rise across every view and every engine, in this
/// process and the ones after it (a tab keeps the versions of an engine that a reload or another
/// tab replaced), so one from before a view was opened again (or the engine was) never passes
/// for one of now. They start from the clock, a thousand to the millisecond, well within what a
/// JavaScript number holds exactly.
pub(crate) fn next_version() -> u64 {
    use std::sync::atomic::{AtomicU64, Ordering};
    static VERSION: AtomicU64 = AtomicU64::new(0);
    let _ = VERSION.compare_exchange(0, crate::rt::now_ms() * 1000, Ordering::Relaxed, Ordering::Relaxed);
    VERSION.fetch_add(1, Ordering::Relaxed)
}

/// Upload ticks change only a pending row. Keep the snapshot and the versioned diff in
/// sync without recomputing room summaries, relations, receipts or the rest of the page.
pub fn upload_progress(c: &Client, room: &str, id: &str, progress: &Value) {
    let mut updates = Vec::new();
    for (key, view) in c.views.borrow_mut().iter_mut() {
        if view.room != room {
            continue;
        }
        let Some(index) = view.items.iter().rposition(|item| item.id == id) else { continue };
        let item = &mut view.items[index];
        let Ok(mut row) = serde_json::from_str::<Value>(&item.json) else { continue };
        if row["isLocal"] != true || row["send"]["state"] != "sending" {
            continue;
        }
        row["send"]["progress"] = progress.clone();
        std::rc::Rc::make_mut(item).json = row.to_string();
        let base = view.version;
        view.version = next_version();
        let delta = json!({ "kind": "diff", "base": base, "v": view.version, "ops": [{ "op": "set", "index": index, "value": row }] });
        updates.push((format!("timeline:{key}"), delta));
    }
    for (topic, delta) in updates {
        c.emit(&topic, "delta", &delta.to_string());
    }
}

/// Shows a view's changes to its subscribers: the ops from the version they have to the next.
pub fn refresh(c: &Client, key: &str) {
    let Some(view) = c.views.borrow_mut().remove(key) else { return };
    let mut view = view;
    let next = items(c, &mut view);
    let topic = format!("timeline:{key}");
    if let Some(ops) = diff::ops(&view.items, &next) {
        let base = view.version;
        view.version = next_version();
        c.emit(&topic, "delta", &format!(r#"{{"kind":"diff","base":{base},"v":{},"ops":{ops}}}"#, view.version));
    }
    view.items = next;
    // Live arrivals can push the first message out of the visible window again.
    let reopen = view.pagination == "start" && matches!(view.kind, ViewKind::Room) && !view.at_start();
    c.views.borrow_mut().insert(key.to_owned(), view);
    if reopen {
        set_pagination(c, key, "idle");
    }
}

/// The whole of a view, as a new version: what a subscriber starts from, and starts again from
/// when a diff doesn't follow on from what it has.
pub fn snapshot(c: &Client, key: &str) {
    let json = {
        let mut views = c.views.borrow_mut();
        let Some(v) = views.get_mut(key) else { return };
        if matches!(v.kind, ViewKind::Opening) { return; }
        v.version = next_version();
        // Include the position even when its event is outside the loaded window.
        let marker = c.with_room(&v.room, |room| {
            room.rec.account_data.get("m.fully_read").and_then(|x| x["event_id"].as_str()).map(str::to_owned)
        }).flatten();
        format!(r#"{{"kind":"snapshot","v":{},"items":{},"pagination":"{}","fullyRead":{}}}"#,
            v.version, diff::snapshot(&v.items), v.pagination, json!(marker))
    };
    c.emit(&format!("timeline:{key}"), "snapshot", &json);
}

pub fn set_pagination(c: &Client, key: &str, state: &'static str) {
    let changed = c.views.borrow_mut().get_mut(key).map(|v| std::mem::replace(&mut v.pagination, state) != state).unwrap_or(false);
    if changed {
        c.emit(&format!("timeline:{key}"), "delta", &format!(r#"{{"kind":"pagination","state":"{state}"}}"#));
    }
}

/// The ids of events shown in a room's main timeline, newest last (for marking read).
pub fn newest_event(c: &Inner, room: &str, thread: Option<&str>) -> Option<String> {
    c.with_room(room, |r| {
        r.events()
            .iter()
            .rev()
            .find(|e| !e.event_id.is_empty() && match thread {
                Some(t) => e.thread_root() == Some(t) || e.event_id == t,
                None => true,
            })
            .map(|e| e.event_id.clone())
    })
    .flatten()
}


