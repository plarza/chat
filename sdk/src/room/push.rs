//! Unread counts, worked out here from the push rules: the server can't read encrypted rooms,
//! so it can't tell a mention from any other message in them.

use futures_util::FutureExt;
use ruma::push::{Action, PushConditionRoomCtx, Ruleset};
use ruma::serde::Raw;
use ruma::{OwnedRoomId, OwnedUserId, UInt};
use serde_json::{Value, json};

use super::Unread;
use crate::client::{Inner, RoomState};
use crate::timeline;

/// The room's own notification setting, if it has one: "all", "mentions" or "mute".
pub fn room_mode(c: &Inner, room: &str) -> Option<&'static str> {
    let account = c.account.borrow();
    mode_of(&account.get("m.push_rules")?["global"], room)
}

pub fn mode_of(g: &Value, room: &str) -> Option<&'static str> {
    let empty = |r: &Value| r["actions"].as_array().is_none_or(|a| a.is_empty() || a.iter().all(|x| x == "dont_notify"));
    if let Some(o) = g["override"].as_array().and_then(|a| a.iter().find(|r| r["rule_id"] == room && r["enabled"] != false))
        && empty(o)
    {
        return Some("mute");
    }
    let r = g["room"].as_array().and_then(|a| a.iter().find(|r| r["rule_id"] == room && r["enabled"] != false))?;
    Some(if empty(r) { "mentions" } else { "all" })
}

fn notifies(actions: &[Action]) -> (bool, bool) {
    let notify = actions.iter().any(|a| matches!(a, Action::Notify));
    let highlight = actions.iter().any(|a| matches!(a, Action::SetTweak(ruma::push::Tweak::Highlight(ruma::push::HighlightTweakValue::Yes))));
    (notify, highlight)
}

pub fn context(c: &Inner, r: &RoomState) -> Option<PushConditionRoomCtx> {
    context_of(&r.rec, &c.me)
}

pub fn context_of(rec: &crate::model::RoomRecord, me: &str) -> Option<PushConditionRoomCtx> {
    let room_id = OwnedRoomId::try_from(rec.id.as_str()).ok()?;
    let id = OwnedUserId::try_from(me).ok()?;
    // What a message has to say to mean me: the name I gave, not one with my id behind it.
    let name = rec.member_content(me).as_ref().and_then(crate::model::given_name).unwrap_or(me).to_owned();
    // Without them nobody may write "@room", and it would never mean anyone.
    let power = super::members::Power::of(rec).to_notify();
    Some(PushConditionRoomCtx::new(room_id, UInt::new_saturating(rec.joined_count.max(1)), id, name).with_power_levels(power))
}

/// Whether an event notifies, and highlights (mentions you).
pub fn evaluate(rules: &Ruleset, ctx: &PushConditionRoomCtx, ev: &crate::model::Event) -> (bool, bool) {
    let json = json!({
        "type": ev.kind, "content": ev.content, "sender": ev.sender, "event_id": ev.event_id,
        "origin_server_ts": ev.ts, "room_id": ctx.room_id, "state_key": ev.state_key,
    });
    let Ok(raw) = serde_json::value::to_raw_value(&json) else { return (false, false) };
    let raw: Raw<ruma::events::AnySyncTimelineEvent> = Raw::from_json(raw);
    rules.get_actions(&raw, ctx).now_or_never().map(notifies).unwrap_or((false, false))
}

thread_local! {
    /// Each event's (notifies, highlights), with what it was worked out under.
    static VERDICTS: std::cell::RefCell<std::collections::HashMap<String, (u64, bool, bool)>> = Default::default();
}

/// What the rules say of `ev`, worked out once while `stamp` (the rules, the room's name and
/// size) stays the same.
fn verdict(rules: &Ruleset, ctx: &PushConditionRoomCtx, stamp: u64, ev: &crate::model::Event) -> (bool, bool) {
    if let Some((s, n, h)) = VERDICTS.with(|v| v.borrow().get(&ev.event_id).copied())
        && s == stamp
    {
        return (n, h);
    }
    let (n, h) = evaluate(rules, ctx, ev);
    VERDICTS.with(|v| {
        let mut v = v.borrow_mut();
        if v.len() > 50_000 {
            v.clear();
        }
        v.insert(ev.event_id.clone(), (stamp, n, h));
    });
    (n, h)
}

pub fn unread(c: &Inner, r: &RoomState, events: &[crate::model::Ev]) -> Unread {
    let me = c.me.as_str();
    // Read up to: your receipt, or your own newest message, whichever is later.
    let receipt = r.rec.receipts.get(me);
    let by_receipt = receipt.and_then(|rc| events.iter().position(|e| e.event_id == rc.event_id));
    let by_own = events.iter().rposition(|e| e.sender == me);
    let from = match (by_receipt, by_own) {
        (Some(a), Some(b)) => Some(a.max(b)),
        (a, b) => a.or(b),
    };
    let after: Vec<&crate::model::Ev> = match (from, receipt) {
        (Some(i), _) => events[i + 1..].iter().collect(),
        (None, Some(rc)) => events.iter().filter(|e| e.ts > rc.ts).collect(),
        // Nothing here says where you read up to (no receipt yet, as on a new sign-in): the
        // server's counts do, not every message this device happens to hold.
        (None, None) => {
            let n = r.rec.notification_count;
            return Unread { messages: n, notifications: n, mentions: r.rec.highlight_count, marked: false };
        }
    };
    let derived = c.derived();
    let (ignored, rules) = (&derived.ignored, &derived.rules);
    let ctx = context(c, r);
    let stamp = {
        use std::hash::{Hash, Hasher};
        let mut h = std::collections::hash_map::DefaultHasher::new();
        derived.generation.hash(&mut h);
        r.rec.joined_count.hash(&mut h);
        ctx.as_ref().map(|x| x.user_display_name.clone()).hash(&mut h);
        h.finish()
    };
    let (mut notifications, mut mentions) = (0u64, 0u64);
    let after: Vec<&crate::model::Ev> = after.into_iter().filter(|e| e.sender != me && !ignored.contains(&e.sender) && timeline::shown(e) && !e.is_state() && !e.redacted).collect();
    let messages = after.len() as u64;
    // The rules for the newest hundred: past that, the count is "a lot" either way.
    for e in after.iter().skip(after.len().saturating_sub(100)) {
        if let Some(ctx) = &ctx {
            let (n, h) = verdict(rules, ctx, stamp, e);
            notifications += n as u64;
            mentions += h as u64;
        }
    }
    // The server counts all of them, where this device may hold only the last few.
    Unread { messages, notifications: notifications.max(r.rec.notification_count), mentions: mentions.max(r.rec.highlight_count), marked: false }
}
