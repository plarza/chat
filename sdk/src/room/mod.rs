//! The room list: every room as a `RoomSummary` (protocol.ts), most recent activity first.

pub mod members;
pub mod push;
pub mod spaces;

use std::collections::BTreeSet;

use serde_json::{Map, Value, json};

use crate::client::{Client, Inner, RoomState};
use crate::timeline::diff::{self, Item};
use crate::model::{Ev, Membership, RoomRecord};
use crate::timeline::{self, Agg};
use crate::rt;

/// A room's name: its own, its address, or who's in it.
pub fn name(rec: &RoomRecord, me: &str) -> String {
    if let Some(n) = rec.any_state("m.room.name", "").and_then(|c| c.get("name").and_then(Value::as_str).map(str::to_owned)).filter(|n| !n.trim().is_empty()) {
        return n;
    }
    if let Some(n) = rec.server_name.clone().filter(|n| !n.trim().is_empty()) {
        return n;
    }
    if let Some(a) = rec.any_state("m.room.canonical_alias", "").and_then(|c| c.get("alias").and_then(Value::as_str).map(str::to_owned)) {
        return a;
    }
    let names: Vec<String> = heroes(rec, me).into_iter().map(|h| h.1.unwrap_or(h.0)).collect();
    match names.len() {
        0 => {
            // An invite with nothing else to go on: who sent it.
            if rec.membership == Membership::Invited
                && let Some(inviter) = inviter(rec, me)
            {
                return inviter.1.unwrap_or(inviter.0);
            }
            "Empty room".into()
        }
        1 => names[0].clone(),
        2 => format!("{} and {}", names[0], names[1]),
        _ => {
            let others = rec.joined_count.saturating_sub(1).max(names.len() as u64) as usize - 2;
            if others <= 1 { format!("{}, {} and {}", names[0], names[1], names[2]) } else { format!("{}, {} and {} others", names[0], names[1], others) }
        }
    }
}

/// The other members who name the room: (user, name, avatar).
pub fn heroes(rec: &RoomRecord, me: &str) -> Vec<(String, Option<String>, Option<String>)> {
    let mut out: Vec<(String, Option<String>, Option<String>)> = rec
        .heroes
        .iter()
        .filter(|h| h.user_id != me)
        .map(|h| {
            let (n, a, _) = timeline::profile(rec, &h.user_id);
            (h.user_id.clone(), h.displayname.clone().or(n), h.avatar_url.clone().or(a))
        })
        .collect();
    if out.is_empty() {
        for (u, e) in rec.members() {
            if *u == me || !matches!(e["content"]["membership"].as_str(), Some("join") | Some("invite")) {
                continue;
            }
            out.push((u.clone(), e["content"]["displayname"].as_str().map(str::to_owned), e["content"]["avatar_url"].as_str().map(str::to_owned)));
            if out.len() >= 5 {
                break;
            }
        }
    }
    out
}

fn inviter(rec: &RoomRecord, me: &str) -> Option<(String, Option<String>)> {
    let ev = rec.stripped.iter().filter_map(|s| serde_json::from_str::<Value>(s).ok()).find(|e| e["type"] == "m.room.member" && e["state_key"] == me)?;
    let sender = ev["sender"].as_str()?.to_owned();
    let name = rec
        .stripped
        .iter()
        .filter_map(|s| serde_json::from_str::<Value>(s).ok())
        .find(|e| e["type"] == "m.room.member" && e["state_key"] == sender.as_str())
        .and_then(|e| e["content"]["displayname"].as_str().map(str::to_owned));
    Some((sender, name))
}

/// Whether an event counts for "latest message": shown, and something said or done.
fn previewable(e: &Ev) -> bool {
    timeline::shown(e)
}

fn preview(rec: &RoomRecord, e: &Ev, agg: Option<&Agg>, me: &str) -> Value {
    let t = timeline::content(rec, e, agg, me);
    let (name, _, _) = timeline::profile(rec, &e.sender);
    let kind = t["type"].as_str().unwrap_or_default();
    let mut p = Map::new();
    p.insert("senderId".into(), e.sender.clone().into());
    if let Some(n) = name {
        p.insert("senderName".into(), n.into());
    }
    p.insert("isOwn".into(), (e.sender == me).into());
    p.insert("text".into(), timeline::preview_of(&t).into());
    p.insert("ts".into(), e.ts.into());
    if kind == "notice" || kind == "call" {
        p.insert("isEvent".into(), true.into());
    }
    if kind == "notice" && t["update"] == true {
        p.insert("update".into(), true.into());
    }
    if let Some(th) = timeline::thumb_of(&t) {
        p.insert("thumb".into(), th.into());
    }
    if let Some(e) = t["html"].as_str().and_then(crate::search::emotes_in) {
        p.insert("emotes".into(), e);
    }
    Value::Object(p)
}

/// An event's latest edit by its sender, as the preview shows it.
fn latest_edit(events: &[Ev], e: &Ev) -> Option<Agg> {
    let edit = events
        .iter()
        .rev()
        .find(|x| !x.redacted && x.sender == e.sender && x.relates_to() == Some(("m.replace", e.event_id.as_str())))
        .and_then(|x| x.content.get("m.new_content").cloned())?;
    Some(Agg { edit: Some(edit), ..Default::default() })
}

/// What the room list shows of a room.
pub fn summary(c: &Inner, r: &RoomState) -> Value {
    let rec = &r.rec;
    let me = c.me.as_str();
    let derived = c.derived();
    let (direct, ignored) = (&derived.direct, &derived.ignored);
    let heroes = heroes(rec, me);
    let is_dm = direct.contains_key(&rec.id) || rec.is_dm;
    let dm_hero = if is_dm && heroes.len() == 1 { heroes.first() } else { None };
    let mut s = Map::new();
    s.insert("id".into(), rec.id.clone().into());
    s.insert("name".into(), name(rec, me).into());
    let avatar = rec
        .any_state("m.room.avatar", "")
        .and_then(|c| c.get("url").and_then(Value::as_str).map(str::to_owned))
        .or_else(|| rec.server_avatar.clone())
        .or_else(|| dm_hero.and_then(|h| h.2.clone()));
    if let Some(a) = avatar {
        s.insert("avatarUrl".into(), a.into());
    }
    if let Some(t) = rec.any_state("m.room.topic", "").and_then(|c| c.get("topic").and_then(Value::as_str).map(str::to_owned)) {
        s.insert("topic".into(), t.into());
    }
    if let Some(a) = rec.any_state("m.room.canonical_alias", "").and_then(|c| c.get("alias").and_then(Value::as_str).map(str::to_owned)) {
        s.insert("alias".into(), a.into());
    }
    s.insert("isDm".into(), is_dm.into());
    s.insert("isSpace".into(), rec.is_space().into());
    s.insert("isEncrypted".into(), (rec.is_encrypted() || rec.stripped_content("m.room.encryption", "").is_some()).into());
    s.insert("isPublic".into(), (rec.any_state("m.room.join_rules", "").and_then(|c| c["join_rule"].as_str().map(|j| j == "public")).unwrap_or(false)).into());
    let tags = rec.account_data.get("m.tag").and_then(|t| t.get("tags")).cloned().unwrap_or(Value::Null);
    s.insert("isFavourite".into(), tags.get("m.favourite").is_some().into());
    s.insert("isLowPriority".into(), tags.get("m.lowpriority").is_some().into());
    s.insert("membership".into(), rec.membership.as_protocol().into());
    if rec.membership == Membership::Invited
        && let Some((id, name)) = inviter(rec, me)
    {
        s.insert("inviterId".into(), id.into());
        if let Some(n) = name {
            s.insert("inviterName".into(), n.into());
        }
    }
    s.insert(
        "heroes".into(),
        heroes.iter().map(|(u, n, a)| json!({ "userId": u, "displayName": n, "avatarUrl": a })).collect::<Vec<_>>().into(),
    );
    s.insert("memberCount".into(), rec.joined_count.into());

    // The latest thing said, and (when that's a change to the chat) the message before it.
    // The newest events say what the list shows: no need to fold the whole history.
    let all = r.events();
    let events = &all[all.len().saturating_sub(crate::client::TAIL)..];
    let echoes = c.sends.borrow().messages(&rec.id, None);
    let visible = |e: &&Ev| previewable(e) && !ignored.contains(&e.sender) && e.thread_root().is_none();
    let latest_ev = events.iter().rev().find(visible);
    let mut latest = latest_ev.map(|e| preview(rec, e, latest_edit(events, e).as_ref(), me));
    if let Some(echo) = echoes.last()
        && latest.as_ref().is_none_or(|l| l["ts"].as_u64().unwrap_or(0) <= echo.ts)
    {
        latest = Some(json!({ "senderId": me, "isOwn": true, "text": echo.preview.clone(), "ts": echo.ts, "sending": true }));
    }
    let cached = rec.summary.as_ref();
    if latest.is_none() && events.is_empty() {
        latest = cached.and_then(|s| s.get("latest").cloned()).filter(|v| !v.is_null());
    }
    let is_update = |p: &Value| p["update"] == true;
    if let Some(l) = &latest {
        if is_update(l) {
            let last = events
                .iter()
                .rev()
                .filter(visible)
                .map(|e| preview(rec, e, latest_edit(events, e).as_ref(), me))
                .find(|p| !is_update(p))
                .or_else(|| cached.and_then(|s| s.get("lastMessage").cloned()).filter(|v| !v.is_null()));
            if let Some(m) = last {
                s.insert("lastMessage".into(), m);
            }
        }
        s.insert("latest".into(), l.clone());
    } else if crate::timeline::chunks::complete(rec) && events.is_empty() {
        s.insert("empty".into(), true.into());
    }

    // Unread: what others said after your receipt.
    let mut unread = push::unread(c, r, events);
    // Not loaded since the start: what it said last time stands.
    if r.events.is_none()
        && let Some(u) = cached.and_then(|s| s.get("unread"))
    {
        unread.messages = unread.messages.max(u["messages"].as_u64().unwrap_or(0));
        unread.notifications = unread.notifications.max(u["notifications"].as_u64().unwrap_or(0));
        unread.mentions = unread.mentions.max(u["mentions"].as_u64().unwrap_or(0));
    }
    let marked = ["m.marked_unread", "com.famedly.marked_unread"].iter().any(|k| rec.account_data.get(*k).and_then(|v| v["unread"].as_bool()).unwrap_or(false));
    s.insert("unread".into(), json!({ "messages": unread.messages, "notifications": unread.notifications, "mentions": unread.mentions, "marked": marked }));
    if let Some(mode) = push::room_mode(c, &rec.id) {
        s.insert("notificationMode".into(), mode.into());
    }
    let participants = timeline::call_participants(rec);
    s.insert("call".into(), json!({ "active": !participants.is_empty(), "participants": participants }));
    if let Some(succ) = rec.state_content("m.room.tombstone", "").and_then(|c| c["replacement_room"].as_str().map(str::to_owned)) {
        s.insert("successor".into(), succ.into());
    }
    let pinned: Vec<Value> = rec.state_content("m.room.pinned_events", "").and_then(|c| c["pinned"].as_array().cloned()).unwrap_or_default();
    s.insert("pinned".into(), pinned.into());
    Value::Object(s)
}

/// Whether the room list shows a room: not left, and not replaced by a room you're in.
fn listed(r: &RoomState, joined: &BTreeSet<String>) -> bool {
    if matches!(r.rec.membership, Membership::Left | Membership::Banned) {
        return false;
    }
    if let Some(succ) = r.rec.state_content("m.room.tombstone", "").and_then(|c| c["replacement_room"].as_str().map(str::to_owned))
        && joined.contains(&succ)
    {
        return false;
    }
    true
}

fn sort_key(c: &Inner, r: &RoomState) -> (u64, u64, u64) {
    let echo = c.sends.borrow().newest_ts(&r.rec.id);
    (echo.max(r.rec.activity), r.rec.bump_stamp, 0)
}

/// Recomputes the changed rooms' summaries and the order, and shows the UI the difference.
pub fn refresh_list(c: &Client, changed: &BTreeSet<String>) {
    let mut summaries: Vec<(String, String)> = Vec::new();
    let order: Vec<Item> = {
        let rooms = c.rooms.borrow();
        let joined: BTreeSet<String> = rooms.values().filter(|r| r.rec.membership == Membership::Joined).map(|r| r.rec.id.clone()).collect();
        let mut ids: Vec<(&RoomState, (u64, u64, u64))> = rooms.values().filter(|r| listed(r, &joined)).map(|r| (r, sort_key(c, r))).collect();
        ids.sort_by(|a, b| b.1.cmp(&a.1).then_with(|| a.0.rec.id.cmp(&b.0.rec.id)));
        let list = c.list.borrow();
        for (r, _) in &ids {
            let id = &r.rec.id;
            if changed.contains(id) || !list.1.contains_key(id) {
                let s = summary(c, r).to_string();
                if list.1.get(id) != Some(&s) {
                    summaries.push((id.clone(), s));
                }
            }
        }
        ids.iter().map(|(r, _)| Item { id: r.rec.id.clone(), json: serde_json::to_string(&r.rec.id).unwrap_or_default() }).collect()
    };
    // Keep the summaries with the rooms, for the next start.
    {
        let mut rooms = c.rooms.borrow_mut();
        for (id, s) in &summaries {
            if let Some(r) = rooms.get_mut(id) {
                let v: Value = serde_json::from_str(s).unwrap_or(Value::Null);
                if r.rec.summary.as_ref() != Some(&v) {
                    r.rec.summary = Some(v);
                    r.dirty = true;
                }
            }
        }
    }
    // Rooms newly in the list go with their summaries, changed or not: the UI has none for them.
    {
        let list = c.list.borrow();
        let before: std::collections::HashSet<&str> = list.0.iter().map(|i| i.id.as_str()).collect();
        for item in &order {
            if !before.contains(item.id.as_str())
                && !summaries.iter().any(|(id, _)| *id == item.id)
                && let Some(s) = list.1.get(&item.id)
            {
                summaries.push((item.id.clone(), s.clone()));
            }
        }
    }
    let loaded = c.list_loaded.get();
    // The first list since the engine opened is the whole list: whoever watches may still hold one
    // from before it closed (the iPhone app, back from the background), which ops would add to.
    let first = !c.list_sent.replace(true);
    let (ops, order_json) = {
        let mut list = c.list.borrow_mut();
        let ops = diff::ops(&list.0, &order);
        let order_json = first.then(|| diff::snapshot(&order));
        list.0 = order;
        for (id, s) in &summaries {
            list.1.insert(id.clone(), s.clone());
        }
        (ops, order_json)
    };
    let rooms_json = format!("[{}]", summaries.iter().map(|(_, s)| s.as_str()).collect::<Vec<_>>().join(","));
    if let Some(order_json) = order_json {
        c.emit("rooms", "delta", &format!(r#"{{"kind":"snapshot","order":{order_json},"rooms":{rooms_json},"loaded":{loaded}}}"#));
    } else {
        if ops.is_none() && summaries.is_empty() && !changed.contains("\u{0}loaded") {
            return;
        }
        c.emit("rooms", "delta", &format!(r#"{{"kind":"delta","ops":{},"rooms":{rooms_json},"loaded":{loaded}}}"#, ops.unwrap_or_else(|| "[]".into())));
    }
    crate::room::spaces::refresh(c);
}


/// Rooms whose latest message isn't known (only reactions and receipts arrived, say): a page
/// of their history, a few rooms at a time, in the background.
pub fn queue_backfills(c: &Client, changed: &BTreeSet<String>) {
    {
        let rooms = c.rooms.borrow();
        let mut q = c.backfills.borrow_mut();
        for id in changed {
            let Some(r) = rooms.get(id) else { continue };
            if r.rec.membership != Membership::Joined || r.rec.is_space() || crate::timeline::chunks::at_start(&r.rec) || q.1.contains(id) {
                continue;
            }
            let has = r.events().iter().any(|e| previewable(e) && e.thread_root().is_none());
            let has_message = r.events().iter().any(|e| previewable(e) && !e.is_state());
            if r.events.is_some() && (!has || !has_message) {
                q.1.insert(id.clone());
                q.0.push(id.clone());
            }
        }
        if q.2 || q.0.is_empty() {
            return;
        }
        q.2 = true;
    }
    let c = c.clone();
    rt::spawn(async move {
        // After what the UI asks for first.
        rt::sleep(1_500).await;
        loop {
            let next = c.backfills.borrow_mut().0.pop();
            let Some(id) = next else { break };
            if c.stopped.get() {
                break;
            }
            for _ in 0..3 {
                match crate::timeline::paginate::back_low(&c, &id, 30).await {
                    Ok(done) => {
                        let has_message = c.with_room(&id, |r| r.events().iter().any(|e| previewable(e) && !e.is_state() && e.thread_root().is_none())).unwrap_or(true);
                        if done || has_message {
                            break;
                        }
                    }
                    Err(_) => break,
                }
            }
        }
        c.backfills.borrow_mut().2 = false;
    });
}

