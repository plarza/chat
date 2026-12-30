//! The room list: every room's `Summary`, most recent activity first.

mod index;
pub use index::{Index, refresh_list};
pub mod members;
pub mod push;
pub mod spaces;
mod summary;
pub use summary::{Call, Emote, Person, Preview, Summary, Unread};

use serde_json::Value;

use crate::client::{Inner, RoomState};
use crate::model::{Ev, Membership, RoomRecord};
use crate::timeline::item::Content;
use crate::timeline::{self, Agg};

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
    let all = heroes(rec, me);
    let names: Vec<String> = all.iter().map(|(user, name, _)| {
        let name = name.clone().unwrap_or_else(|| crate::model::short_name(user).to_owned());
        // Two of one name that the chat's members didn't tell apart: they aren't all here yet.
        let twice = all.iter().any(|(u, n, _)| u != user && n.as_deref().unwrap_or(crate::model::short_name(u)) == name);
        if twice { format!("{name} ({user})") } else { name }
    }).collect();
    match names.len() {
        0 => {
            // An invite with nothing else to go on: who sent it.
            if rec.membership == Membership::Invited
                && let Some(inviter) = inviter(rec, me)
            {
                return inviter.1;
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
            let known = rec.names().by_user.contains_key(&h.user_id);
            let (n, a, _) = timeline::profile(rec, &h.user_id);
            let given = h.displayname.clone().filter(|n| !known && !n.trim().is_empty());
            (h.user_id.clone(), given.or(n), h.avatar_url.clone().or(a))
        })
        .collect();
    if out.is_empty() {
        for (u, e) in rec.members() {
            if *u == me || !matches!(e["content"]["membership"].as_str(), Some("join") | Some("invite")) {
                continue;
            }
            out.push((u.clone(), timeline::profile(rec, u).0, e["content"]["avatar_url"].as_str().map(str::to_owned)));
            if out.len() >= 5 {
                break;
            }
        }
    }
    out
}

pub(crate) fn inviter(rec: &RoomRecord, me: &str) -> Option<(String, String)> {
    let ev = rec.stripped.iter().filter_map(|s| serde_json::from_str::<Value>(s).ok()).find(|e| e["type"] == "m.room.member" && e["state_key"] == me)?;
    let sender = ev["sender"].as_str()?.to_owned();
    let name = rec
        .stripped
        .iter()
        .filter_map(|s| serde_json::from_str::<Value>(s).ok())
        .find(|e| e["type"] == "m.room.member" && e["state_key"] == sender.as_str())
        .and_then(|e| crate::model::given_name(&e["content"]).map(str::to_owned))
        .unwrap_or_else(|| crate::model::short_name(&sender).to_owned());
    Some((sender, name))
}

/// Whether an event counts for "latest message": shown, and something said or done.
fn previewable(e: &Ev) -> bool {
    timeline::shown(e)
}

fn preview(rec: &RoomRecord, e: &Ev, agg: Option<&Agg>, me: &str) -> Preview {
    let c = timeline::content(rec, e, agg, me);
    Preview {
        sender_id: e.sender.clone(),
        sender_name: timeline::profile(rec, &e.sender).0,
        is_own: e.sender == me,
        text: c.preview(),
        ts: e.ts,
        sending: false,
        failed: false,
        is_event: matches!(c, Content::Notice { .. } | Content::Call { .. }),
        update: matches!(c, Content::Notice { update: true, .. }),
        thumb: c.thumbnail().map(str::to_owned),
        emotes: if let Content::Text { html: Some(h), .. } = &c { crate::search::emotes_in(h).unwrap_or_default() } else { Default::default() },
    }
}

/// An event's latest edit by its sender, as the preview shows it.
fn latest_edit(events: &[Ev], e: &Ev) -> Option<Agg> {
    let edit = events.iter()
        .filter(|x| !x.redacted && x.sender == e.sender && x.kind == e.kind && !x.is_state()
            && !e.is_state() && x.relates_to() == Some(("m.replace", e.event_id.as_str())))
        .filter_map(|x| Some(((x.ts, &x.event_id), x.content.get("m.new_content")?.as_object()?)))
        .max_by_key(|(order, _)| *order)
        .map(|(_, content)| Value::Object(content.clone()))?;
    Some(Agg { edit: Some(edit), ..Default::default() })
}

/// What the room list shows of a room.
pub fn summary(c: &Inner, r: &RoomState) -> Summary {
    let rec = &r.rec;
    let me = c.me.as_str();
    let derived = c.derived();
    let ignored = &derived.ignored;
    let text = |kind: &str, field: &str| rec.any_state(kind, "").and_then(|c| c.get(field).and_then(Value::as_str).map(str::to_owned));
    let heroes = heroes(rec, me);
    let is_dm = derived.direct.contains_key(&rec.id) || rec.is_dm;
    let dm_hero = if is_dm && heroes.len() == 1 { heroes.first() } else { None };
    let tags = rec.account_data.get("m.tag").and_then(|t| t.get("tags"));
    let tagged = |tag: &str| tags.is_some_and(|t| t.get(tag).is_some());
    let inviter = if rec.membership == Membership::Invited { inviter(rec, me) } else { None };

    // The latest thing said, and (when that's a change to the chat) the message before it.
    // The newest events say what the list shows: no need to fold the whole history.
    let all = r.events();
    let events = &all[all.len().saturating_sub(crate::client::TAIL)..];
    let visible = |e: &&Ev| previewable(e) && !ignored.contains(&e.sender) && e.thread_root().is_none();
    let shown = |e: &Ev| preview(rec, e, latest_edit(events, e).as_ref(), me);
    let mut latest = events.iter().rev().find(visible).map(shown);
    if let Some(echo) = c.sends.borrow().messages(&rec.id, None).last()
        && latest.as_ref().is_none_or(|l| l.ts <= echo.ts)
    {
        let failed = matches!(echo.state, crate::timeline::send::State::Failed { .. });
        latest = Some(Preview { sender_id: me.to_owned(), is_own: true, text: echo.preview.clone(), ts: echo.ts, sending: !failed, failed, ..Default::default() });
    }
    let cached = rec.summary.as_ref();
    if latest.is_none() && events.is_empty() {
        latest = cached.and_then(|s| s.latest.clone());
    }
    let last_message = if latest.as_ref().is_some_and(|l| l.update) {
        events.iter().rev().filter(visible).map(shown).find(|p| !p.update).or_else(|| cached.and_then(|s| s.last_message.clone()))
    } else {
        None
    };

    // Unread: what others said after your receipt.
    let mut unread = push::unread(c, r, events);
    // Not loaded since the start: what it said last time stands.
    if r.events.is_none()
        && let Some(u) = cached.map(|s| &s.unread)
    {
        unread.messages = unread.messages.max(u.messages);
        unread.notifications = unread.notifications.max(u.notifications);
        unread.mentions = unread.mentions.max(u.mentions);
    }
    unread.marked = ["m.marked_unread", "com.famedly.marked_unread"].iter().any(|k| rec.account_data.get(*k).and_then(|v| v["unread"].as_bool()).unwrap_or(false));
    let participants = timeline::call_participants(rec);
    Summary {
        id: rec.id.clone(),
        name: name(rec, me),
        avatar_url: text("m.room.avatar", "url").or_else(|| rec.server_avatar.clone()).or_else(|| dm_hero.and_then(|h| h.2.clone())),
        topic: text("m.room.topic", "topic"),
        alias: text("m.room.canonical_alias", "alias"),
        is_dm,
        is_space: rec.is_space(),
        is_encrypted: rec.is_encrypted() || rec.stripped_content("m.room.encryption", "").is_some(),
        is_public: text("m.room.join_rules", "join_rule").is_some_and(|r| r == "public"),
        is_favourite: tagged("m.favourite"),
        is_low_priority: tagged("m.lowpriority"),
        membership: rec.membership,
        inviter_name: inviter.as_ref().map(|i| i.1.clone()),
        inviter_id: inviter.map(|i| i.0),
        heroes: heroes.into_iter().map(|(user_id, display_name, avatar_url)| Person { user_id, display_name, avatar_url }).collect(),
        member_count: rec.joined_count,
        unread,
        notification_mode: push::room_mode(c, &rec.id).map(str::to_owned),
        empty: latest.is_none() && events.is_empty() && timeline::chunks::complete(rec),
        latest,
        last_message,
        call: Call { active: !participants.is_empty(), participants },
        successor: rec.state_str("m.room.tombstone", "", "replacement_room"),
        pinned: rec.state_content("m.room.pinned_events", "").and_then(|c| serde_json::from_value(c["pinned"].clone()).ok()).unwrap_or_default(),
        typing: r.typing.iter().take(3).map(|u| timeline::display_name(rec, u)).collect(),
    }
}

/// Whether the room list shows a room: not left, and not replaced by a room you're in.
fn listed(r: &RoomState, rooms: &std::collections::HashMap<String, RoomState>) -> bool {
    if matches!(r.rec.membership, Membership::Left | Membership::Banned) {
        return false;
    }
    if let Some(succ) = r.rec.state_content("m.room.tombstone", "").and_then(|c| c["replacement_room"].as_str().map(str::to_owned))
        && rooms.get(&succ).is_some_and(|room| room.rec.membership == Membership::Joined)
    {
        return false;
    }
    true
}
