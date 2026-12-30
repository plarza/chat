//! A push's message in words, for the iPhone's notification extension: who sent what, where.
//!
//! The push names the event; this fetches it and decrypts it. A key the device doesn't have yet
//! (the app was in the background, not syncing) is fetched first with the keys sent since.

use std::rc::Rc;

use serde_json::{Value, json};

use crate::client::Client;
use crate::error::Result;
use crate::model::Event;
use crate::{crypto, room, rt, sync, timeline};

/// Tries to decrypt it.
async fn read(c: &Client, room_id: &str, ev: &crate::model::Ev) -> crate::model::Ev {
    let mut rec = ev.rec.clone();
    crypto::decrypt_record(c, room_id, &mut rec).await;
    Event::parse(rec).map_or_else(|| ev.clone(), Rc::new)
}

pub async fn describe(c: &Client, room_id: &str, event_id: &str) -> Result<Value> {
    // Only this room, from the store: an extension has little memory.
    if c.with_room(room_id, |_| ()).is_none()
        && let Some(rec) = c.store.room(room_id).await?
    {
        c.rooms.borrow_mut().insert(room_id.to_owned(), crate::client::RoomState::new(rec));
    }
    let mut ev = timeline::relations::fetch_event(c, room_id, event_id).await?;
    let unread = |ev: &Event| ev.encrypted && ev.rec.clear.is_none();
    // While another process has the keys (the app, or a notification beside this one) they are its to change: the one this message needs is
    // about to be in the store. It may also leave before it got that far, or be ended: then they are this one's, to go and fetch it.
    let mut fetched = false;
    for tries in 0..16 {
        if !unread(&ev) {
            break;
        }
        if tries > 0 {
            rt::sleep(256).await;
        }
        ev = read(c, room_id, &ev).await;
        if !unread(&ev) {
            break;
        }
        match crate::account::take_keys(c).await {
            Ok(true) if !fetched => {
                if let Err(e) = sync::catch_up_keys(c).await {
                    aza_rt::warn!("no new keys for a notification", why = aza_rt::kind(&e), status = e.status());
                }
                fetched = true;
                ev = read(c, room_id, &ev).await;
            }
            // All that was sent to this device is here, and the key isn't among it.
            Ok(true) => break,
            Ok(false) => {}
            Err(e) => aza_rt::warn!("the keys couldn't be taken over", why = aza_rt::kind(&e)),
        }
    }
    let me = c.me.clone();
    let described = c.with_room(room_id, |r| {
        let summary = room::summary(c, r);
        let content = timeline::content(&r.rec, &ev, None, &me);
        let (name, avatar, _) = timeline::profile(&r.rec, &ev.sender);
        (summary, content, name, avatar)
    });
    let mention = ev.content["m.mentions"]["user_ids"].as_array().is_some_and(|ids| ids.iter().any(|u| u == me.as_str()));
    let decrypted = !(ev.encrypted && ev.rec.clear.is_none());
    Ok(match described {
        Some((summary, content, name, avatar)) => json!({
            "roomName": summary.name,
            "roomAvatar": summary.avatar_url,
            "isDm": summary.is_dm,
            "senderId": ev.sender,
            "senderName": name,
            "senderAvatar": avatar,
            "text": content.preview(),
            "decrypted": decrypted,
            "mention": mention,
        }),
        // A room this device hasn't synced (an invite on a new device): what the event says.
        None => json!({ "isDm": false, "senderId": ev.sender, "text": ev.content["body"].as_str().unwrap_or_default(), "decrypted": decrypted, "mention": mention }),
    })
}
