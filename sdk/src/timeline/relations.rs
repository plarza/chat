//! Events that aren't in a room's stored timeline (what a reply quotes, a thread's root),
//! fetched once and kept for the session. One fetch per event at a time.

use std::collections::BTreeSet;
use std::rc::Rc;

use crate::client::Client;
use crate::error::{Error, Result};
use crate::model::{EvRecord, Event, Ev};
use crate::{api, crypto, rt};

pub async fn fetch_event(c: &Client, room: &str, event_id: &str) -> Result<Ev> {
    if let Some(e) = c.with_room(room, |r| r.find(event_id).cloned()).flatten() {
        return Ok(e);
    }
    if let Some(found) = c.fetched.borrow().get(event_id) {
        return found.clone().ok_or_else(|| Error::invalid("That message isn't available"));
    }
    let path = format!("/_matrix/client/v3/rooms/{}/event/{}", api::encode(room), api::encode(event_id));
    match c.api.get(&path).await {
        Ok(v) => {
            let mut rec = EvRecord { seq: 0, raw: v.to_string(), clear: None, shield: None, utd: None, txn: None, redacted_by: None };
            crypto::decrypt_record(c, room, &mut rec).await;
            let ev = Rc::new(Event::parse(rec).ok_or_else(|| Error::invalid("A malformed event"))?);
            // Not decryptable yet: not kept, so the next look asks again.
            if !(ev.encrypted && ev.rec.clear.is_none()) {
                c.fetched.borrow_mut().insert(event_id.to_owned(), Some(ev.clone()));
            }
            Ok(ev)
        }
        Err(e) if matches!(e.status(), Some(404) | Some(403)) => {
            c.fetched.borrow_mut().insert(event_id.to_owned(), None);
            Err(e)
        }
        Err(e) => Err(e),
    }
}

/// Fetches an event in the background, then shows the room again.
pub fn fetch_later(c: &Client, room: &str, event_id: &str) {
    if !c.fetching.borrow_mut().insert(event_id.to_owned()) {
        return;
    }
    let (c, room, id) = (c.clone(), room.to_owned(), event_id.to_owned());
    rt::spawn(async move {
        let _ = fetch_event(&c, &room, &id).await;
        c.fetching.borrow_mut().remove(&id);
        if c.fetched.borrow().contains_key(&id) {
            let mut set = BTreeSet::new();
            set.insert(room);
            c.refresh(&set);
        }
    });
}

/// The event is in the room's history already, or the room is gone.
async fn placed_or_gone(c: &Client, room: &str, event_id: &str) -> Result<bool> {
    Ok(!c.room_exists(room) || !crate::timeline::paginate::positions(c, room, &[Some(event_id.to_owned())]).await?.is_empty())
}

/// Puts an event this device sent into its room's timeline, when sync hasn't brought it.
pub async fn fetch_into_timeline(c: &Client, room: &str, event_id: &str, txn: Option<&str>) -> Result<()> {
    if placed_or_gone(c, room, event_id).await? {
        return Ok(());
    }
    let path = format!("/_matrix/client/v3/rooms/{}/event/{}", api::encode(room), api::encode(event_id));
    let v = c.api.get(&path).await?;
    let mut rec = EvRecord { seq: 0, raw: v.to_string(), clear: None, shield: None, utd: None, txn: txn.map(str::to_owned), redacted_by: None };
    crypto::decrypt_record(c, room, &mut rec).await;
    // Sync may have brought it meanwhile.
    if placed_or_gone(c, room, event_id).await? {
        return Ok(());
    }
    c.with_room_mut(room, |r| {
        let rec = crate::timeline::chunks::apply_own(&mut r.rec, rec);
        for ev in r.place(vec![rec]) {
            r.rec.activity = r.rec.activity.max(ev.ts);
        }
    });
    c.persist(crate::store::Batch::default(), false).await
}
