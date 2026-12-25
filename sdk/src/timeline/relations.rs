//! Events that aren't in a room's stored timeline (what a reply quotes, a thread's root),
//! fetched once and kept for the session. One fetch per event at a time.

use std::collections::BTreeSet;
use std::rc::Rc;

use crate::client::Client;
use crate::error::{Error, Result};
use crate::model::{EvRecord, Event, Ev};
use crate::{api, crypto};

pub async fn fetch_event(c: &Client, room: &str, event_id: &str) -> Result<Ev> {
    if let Some(e) = c.with_room(room, |r| r.find(event_id).cloned()).flatten() {
        return Ok(e);
    }
    if let Some(found) = c.fetched.borrow().get(event_id) {
        return found.clone().ok_or_else(|| Error::invalid("That message isn't available"));
    }
    // Most of a chat isn't in memory, but it's here.
    if let Some((_, rec)) = c.store.events_by_id(vec![event_id.to_owned()]).await?.into_iter().find(|(r, _)| r == room)
        && let Some(ev) = Event::parse(rec).filter(|e| !e.encrypted || e.rec.clear.is_some())
    {
        let ev = Rc::new(ev);
        c.fetched.borrow_mut().insert(event_id.to_owned(), Some(ev.clone()));
        return Ok(ev);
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
    c.runtime.clone().spawn(async move {
        let _ = fetch_event(&c, &room, &id).await;
        c.fetching.borrow_mut().remove(&id);
        if c.fetched.borrow().contains_key(&id) {
            let mut set = BTreeSet::new();
            set.insert(room);
            c.refresh(&set);
        }
    });
}

