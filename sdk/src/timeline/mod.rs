//! What the screens show of a room: its events as rows (`item`).
//!
//! A room's events are folded together first (edits onto what they edit, reactions and poll
//! votes onto what they're on, thread replies into their root's summary), then turned into
//! items, with day dividers, the "New" marker and the room's start between them. Each item keeps
//! its id for good: a message sent here is `txn:<id>` from its local echo onwards, so the row
//! the UI drew for it is the row it keeps.

mod projection;
pub use projection::{Projection, items};
pub mod chunks;
pub mod item;
pub mod paginate;
pub mod relations;
pub mod send;

use std::borrow::Cow;
use std::collections::{BTreeMap, HashMap};

use std::rc::Rc;

use serde_json::{Value, json};

use crate::client::{Client, Inner, RoomState, View, ViewKind};
use crate::model::{Ev, Event, RoomRecord};
use item::{Answer, Content, File, Item, Kind, Media, Message, Quote, QuoteState, Reaction, Row, Say, Sending};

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

/// What an event is about, of the messages before it, whether or not it has been redacted: what it
/// changes the row of (true), and what it only quotes.
pub fn about(ev: &Event) -> Vec<(String, bool)> {
    let clear = ev.rec.clear.as_deref().and_then(|c| serde_json::from_str::<Value>(c).ok());
    let raw = (ev.redacted || ev.kind == "m.room.redaction").then(|| serde_json::from_str::<Value>(&ev.rec.raw).ok()).flatten();
    let mut out = Vec::new();
    for c in [Some(&ev.content), clear.as_ref().filter(|_| ev.redacted).map(|c| &c["content"]), raw.as_ref().map(|r| &r["content"])].into_iter().flatten() {
        let r = &c["m.relates_to"];
        if let (Some(_), Some(id)) = (r["rel_type"].as_str(), r["event_id"].as_str()) {
            out.push((id.to_owned(), true));
        }
        if let Some(id) = crate::model::replied(c) {
            out.push((id.to_owned(), false));
        }
        if ev.kind == "m.room.redaction" && let Some(id) = c["redacts"].as_str() {
            out.push((id.to_owned(), true));
        }
    }
    if let Some(id) = raw.as_ref().and_then(|r| r["redacts"].as_str()) {
        out.push((id.to_owned(), true));
    }
    out.sort();
    out.dedup();
    out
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

fn text_at(v: &Value, k: &str) -> Option<String> {
    v.get(k).and_then(Value::as_str).map(str::to_owned)
}

fn media_info(c: &Value) -> Media {
    let info = c.get("info").unwrap_or(&Value::Null);
    Media {
        source: media_ref(c).unwrap_or_default(),
        thumbnail: thumb_ref(info),
        mimetype: text_at(info, "mimetype"),
        size: num(info.get("size")),
        width: num(info.get("w")),
        height: num(info.get("h")),
        blurhash: text_at(info, "xyz.amorgan.blurhash").or_else(|| text_at(info, "blurhash")),
        duration_ms: num(info.get("duration")).or_else(|| num(c.get("org.matrix.msc1767.audio")?.get("duration"))),
        animated: info.get("is_animated").and_then(Value::as_bool).unwrap_or(false),
    }
}

/// A message's content (`m.room.message`).
fn message_content(c: &Value, is_reply: bool) -> Content {
    let msgtype = c.get("msgtype").and_then(Value::as_str).unwrap_or("m.text");
    let body = c.get("body").and_then(Value::as_str).unwrap_or_default();
    match msgtype {
        "m.image" | "m.video" | "m.audio" | "m.file" => {
            let voice = c.get("org.matrix.msc3245.voice").is_some() || c.get("m.voice").is_some();
            let kind = match msgtype {
                "m.image" => File::Image,
                "m.video" => File::Video,
                "m.audio" if voice => File::Voice,
                "m.audio" => File::Audio,
                _ => File::File,
            };
            // A body that differs from the file's name is its caption.
            let (filename, caption) = match c.get("filename").and_then(Value::as_str) {
                Some(f) if f != body => (f.to_owned(), Some(body.to_owned())),
                _ => (body.to_owned(), None),
            };
            let html = caption.as_ref().and_then(|_| html_of(c));
            let waveform = c.get("org.matrix.msc1767.audio").or_else(|| c.get("m.audio_details")).and_then(|a| a.get("waveform")).and_then(Value::as_array);
            let waveform = waveform.into_iter().flatten().filter_map(Value::as_u64).collect();
            Content::Media { kind, filename, caption, html, media: media_info(c), waveform }
        }
        "m.location" => Content::Location { body: body.to_owned(), geo: text_at(c, "geo_uri").unwrap_or_default() },
        _ => Content::Text {
            say: match msgtype {
                "m.notice" => Say::Notice,
                "m.emote" => Say::Emote,
                _ => Say::Text,
            },
            body: if is_reply { strip_reply_fallback(body) } else { body.to_owned() },
            html: html_of(c).map(|h| if is_reply { strip_mx_reply(&h) } else { h }),
            mentions: c.get("m.mentions").and_then(|m| m.get("user_ids")).and_then(Value::as_array).into_iter().flatten().filter_map(|u| u.as_str().map(str::to_owned)).collect(),
        },
    }
}

fn membership_text(ev: &Event) -> (String, bool) {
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
fn poll_content(c: &Value, agg: Option<&Agg>, me: &str, ended: bool) -> Content {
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
    let answers = answers
        .iter()
        .filter_map(|a| {
            let id = a.get("id").or_else(|| a.get("m.id")).and_then(Value::as_str)?;
            let (votes, mine) = tally.get(id).cloned().unwrap_or_default();
            Some(Answer { id: id.to_owned(), text: text_of(a), votes, mine })
        })
        .collect();
    Content::Poll { question, answers, ended, most: max }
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

/// What one event says, to someone who knows the chat's people.
pub fn content(rec: &RoomRecord, ev: &Event, agg: Option<&Agg>, me: &str) -> Content {
    says(&display_name(rec, &ev.sender), &|| rec_call_active(rec), ev, agg, me)
}

/// What one event says. `who`: its sender, by name.
pub fn says(who: &str, active: &dyn Fn() -> bool, ev: &Event, agg: Option<&Agg>, me: &str) -> Content {
    if ev.redacted {
        return Content::Redacted { reason: ev.unsigned.get("redacted_because").and_then(|r| text_at(&r["content"], "reason")) };
    }
    if ev.encrypted && ev.rec.clear.is_none() {
        return Content::Unread { cause: ev.rec.utd.as_ref().map(|u| u.cause.clone()).unwrap_or_else(|| "Unable to decrypt".into()) };
    }
    let c = agg.and_then(|a| a.edit.as_ref()).unwrap_or(&ev.content);
    match ev.kind.as_str() {
        "m.room.message" => message_content(c, ev.reply_to().is_some()),
        "m.sticker" => Content::Media {
            kind: File::Sticker,
            filename: text_at(c, "body").unwrap_or_else(|| "Sticker".into()),
            caption: None,
            html: None,
            media: media_info(c),
            waveform: vec![],
        },
        "m.poll.start" | "org.matrix.msc3381.poll.start" => poll_content(c, agg, me, agg.is_some_and(|a| a.ended)),
        "m.call.invite" => Content::Call { text: format!("{who} started a call"), active: false },
        "m.rtc.notification" | "org.matrix.msc4075.rtc.notification" => Content::Call { text: format!("{who} started a call"), active: active() },
        "m.room.member" => {
            let (text, update) = membership_text(ev);
            Content::Notice { text, user: ev.state_key.clone(), update }
        }
        _ if ev.is_state() => Content::Notice { text: state_text(ev, who), user: None, update: true },
        other => Content::Unsupported { kind: other.to_owned() },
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

/// Another event in small (a reply's quote, a thread's latest reply).
pub fn embedded(cx: &Ctx, event_id: &str) -> Quote {
    let ev = cx.positions.get(event_id).map(|&i| cx.base[i].clone()).or_else(|| cx.room.find(event_id).cloned()).or_else(|| cx.c.fetched.borrow().get(event_id).cloned().flatten());
    match ev {
        Some(e) => {
            let c = content(&cx.room.rec, &e, cx.agg.get(&e.event_id), &cx.c.me);
            Quote {
                event_id: event_id.to_owned(),
                sender: Some(e.sender.clone()),
                name: profile(&cx.room.rec, &e.sender).0,
                preview: c.preview(),
                thumbnail: c.thumbnail().map(str::to_owned),
                state: QuoteState::Ready,
            }
        }
        None => {
            let missing = cx.c.fetched.borrow().contains_key(event_id);
            Quote { event_id: event_id.to_owned(), state: if missing { QuoteState::Unavailable } else { QuoteState::Pending }, ..Default::default() }
        }
    }
}

pub fn event_item(cx: &Ctx, ev: &Event, read_by: Vec<(String, u64)>) -> Row {
    let rec = &cx.room.rec;
    let facts = Facts {
        me: &cx.c.me,
        ignored: cx.ignored,
        who: &|user| profile(rec, user),
        named: &|user| display_name(rec, user),
        quote: &|id| embedded(cx, id),
        active: &|| rec_call_active(rec),
    };
    row_of(&facts, ev, cx.agg.get(&ev.event_id), read_by)
}

/// What a row says that isn't in its event or in what's folded onto it.
pub struct Facts<'a> {
    pub me: &'a str,
    pub ignored: &'a std::collections::BTreeSet<String>,
    /// Someone's name, picture, and whether another goes by the same name.
    pub who: &'a dyn Fn(&str) -> (Option<String>, Option<String>, bool),
    pub named: &'a dyn Fn(&str) -> String,
    pub quote: &'a dyn Fn(&str) -> Quote,
    pub active: &'a dyn Fn() -> bool,
}

pub fn row_of(f: &Facts, ev: &Event, agg: Option<&Agg>, read_by: Vec<(String, u64)>) -> Row {
    let me = f.me;
    let content = says(&(f.named)(&ev.sender), f.active, ev, agg, me);
    let (name, avatar, ambiguous) = (f.who)(&ev.sender);
    let own = ev.sender == me;
    let id = match ev.txn_id() {
        Some(txn) if own => format!("txn:{txn}"),
        _ => ev.event_id.clone(),
    };
    let editable = own && matches!(content, Content::Text { .. } | Content::Media { kind: File::Image | File::Video | File::Audio | File::Voice | File::File, .. });
    let reactions = agg.map(|a| a.reactions.as_slice()).unwrap_or_default().iter().filter_map(|(key, all)| {
        let senders: Vec<String> = all.iter().filter(|u| !f.ignored.contains(*u)).cloned().collect();
        (!senders.is_empty()).then(|| Reaction { key: key.clone(), mine: all.iter().any(|u| u == me), senders })
    });
    let message = Message {
        event_id: Some(ev.event_id.clone()),
        txn: ev.txn_id().map(str::to_owned),
        sender: ev.sender.clone(),
        name,
        avatar,
        ambiguous,
        own,
        ts: ev.ts,
        edited: !ev.redacted && agg.is_some_and(|a| a.edit.is_some()),
        editable,
        can_reply: !ev.is_state() && !ev.redacted,
        reactions: reactions.collect(),
        read_by,
        sending: None,
        reply: ev.reply_to().map(|r| (f.quote)(r)),
        thread_root: ev.thread_root().map(str::to_owned),
        thread: agg.filter(|a| !a.thread.is_empty()).map(|a| (a.thread.len() as u64, a.thread.last().map(|l| (f.quote)(&l.event_id)))),
        shield: ev.rec.shield.clone(),
        jumbo: matches!(&content, Content::Text { html: None, body, .. } if only_emoji(body)),
        content,
    };
    Row { id, kind: Kind::Message(message) }
}

/// A quote that isn't here yet is fetched once a row that shows it is made.
fn fetch_quote(c: &Client, room: &str, row: &Row) {
    if let Some(q) = row.message().and_then(|m| m.reply.as_ref()) && q.state == QuoteState::Pending {
        relations::fetch_later(c, room, &q.event_id);
    }
}

fn push_day(out: &mut Vec<Item>, days: &mut HashMap<String, usize>, day: &str, midnight: u64) {
    let n = days.entry(day.to_owned()).or_insert(0);
    *n += 1;
    let id = if *n == 1 { day.to_owned() } else { format!("{day}#{n}") };
    out.push(Rc::new(Row { id, kind: Kind::Day(midnight) }));
}

/// A number for each opening of a view: a load that finishes late can't pass for a newer one.
pub(crate) fn next_opening() -> u64 {
    use std::sync::atomic::{AtomicU64, Ordering};
    static NEXT: AtomicU64 = AtomicU64::new(1);
    NEXT.fetch_add(1, Ordering::Relaxed)
}

/// An upload got further: its row changes, and nothing else is worked out again.
pub fn upload_progress(c: &Client, room: &str, id: &str, progress: (u64, u64)) {
    for (key, view) in c.views.borrow_mut().iter_mut() {
        if view.room != room {
            continue;
        }
        let Some(item) = view.items.iter_mut().rev().find(|item| item.id == id) else { continue };
        let row = Rc::make_mut(item);
        if let Kind::Message(m) = &mut row.kind
            && let Some(Sending::Going(p)) = &mut m.sending
        {
            *p = Some(progress);
            c.feeds.wake(&format!("timeline:{key}"));
        }
    }
}

/// Works a view out again if something changed under it: only when someone looks.
pub fn current(c: &Client, key: &str) {
    let Some(mut view) = c.views.borrow_mut().remove(key) else { return };
    if view.dirty && !matches!(view.kind, ViewKind::Opening) {
        view.dirty = false;
        view.items = items(c, &mut view);
        if matches!(view.kind, ViewKind::Room) {
            crate::pages::meet(c, &view.room);
        }
    }
    c.views.borrow_mut().insert(key.to_owned(), view);
}

/// Where a view is with its older messages.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub enum Pagination {
    #[default]
    Idle,
    Loading,
    /// The first message is shown.
    Start,
}

pub fn set_pagination(c: &Client, key: &str, state: Pagination) {
    let changed = c.views.borrow_mut().get_mut(key).is_some_and(|v| std::mem::replace(&mut v.pagination, state) != state);
    if changed {
        c.feeds.wake(&format!("timeline:{key}"));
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
