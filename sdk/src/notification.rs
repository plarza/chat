//! A push's message in words, for the iPhone's notification extension: who sent what, where.
//!
//! The push names the event; this fetches it and decrypts it. A key the device doesn't have yet
//! (the app was in the background, not syncing) is fetched first with the keys sent since.

use serde_json::{Value, json};

use crate::client::Client;
use crate::error::Result;
use crate::{room, sync, timeline};

pub async fn describe(c: &Client, room_id: &str, event_id: &str, catch_up: bool) -> Result<Value> {
    // Only this room, from the store: an extension has little memory.
    if c.with_room(room_id, |_| ()).is_none()
        && let Some(rec) = c.store.room(room_id).await?
    {
        c.rooms.borrow_mut().insert(room_id.to_owned(), crate::client::RoomState::new(rec));
    }
    let mut ev = timeline::relations::fetch_event(c, room_id, event_id).await?;
    if ev.encrypted && ev.rec.clear.is_none() && catch_up {
        if let Err(e) = sync::catch_up_keys(c).await {
            crate::rt::warn(&format!("[notification] keys: {e}"));
        }
        c.fetched.borrow_mut().remove(event_id);
        ev = timeline::relations::fetch_event(c, room_id, event_id).await?;
    }
    let me = c.me.clone();
    let described = c.with_room(room_id, |r| {
        let summary = room::summary(c, r);
        let content = timeline::content(&r.rec, &ev, None, &me);
        let (name, avatar, _) = timeline::profile(&r.rec, &ev.sender);
        (summary, content, name, avatar)
    });
    let (summary, content, name, avatar) = match described {
        Some(d) => d,
        // A room this device hasn't synced (an invite on a new device): what the event says.
        None => (json!({ "id": room_id }), json!({ "type": "text", "kind": "text", "body": ev.content["body"].as_str().unwrap_or_default() }), None, None),
    };
    let text = timeline::preview_of(&content);
    let mentions = ev.content["m.mentions"]["user_ids"].as_array().is_some_and(|ids| ids.iter().any(|u| u == me.as_str()));
    Ok(json!({
        "roomId": room_id,
        "eventId": event_id,
        "roomName": summary["name"],
        "roomAvatar": summary["avatarUrl"],
        "isDm": summary["isDm"].as_bool().unwrap_or(false),
        "senderId": ev.sender,
        "senderName": name,
        "senderAvatar": avatar,
        "text": text,
        "decrypted": !(ev.encrypted && ev.rec.clear.is_none()),
        "mention": mentions,
        "isOwn": ev.sender == me,
        "type": content["type"],
    }))
}
