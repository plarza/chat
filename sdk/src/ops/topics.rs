//! The topics the UI subscribes to: timelines (a room, a thread, pinned, around an event) and typing.


use crate::client::Client;
use crate::error::{Error, Result};
use crate::client::View;
use crate::timeline::{paginate, relations};
use crate::crypto::recovery;
use crate::{js, sync, timeline};


/// Starts a topic: `timeline:<room>[|<thread>|pinned|at:<event>]` or `typing:<room>`.
pub async fn subscribe(c: &Client, topic: &str) -> Result<()> {
    let Some(key) = topic.strip_prefix("timeline:") else {
        if let Some(room) = topic.strip_prefix("typing:") {
            let users = c.with_room(room, |r| r.typing.clone()).unwrap_or_default();
            c.emit(topic, "snapshot", &serde_json::to_string(&users)?);
        }
        return Ok(());
    };
    let (room, rest) = match key.split_once('|') {
        Some((r, t)) => (r.to_owned(), Some(t.to_owned())),
        None => (key.to_owned(), None),
    };
    if !c.room_exists(&room) {
        return Err(Error::invalid(format!("Unknown room {room}")));
    }
    let (thread, special) = match rest.as_deref() {
        Some("pinned") => (None, Some("pinned".to_owned())),
        Some(at) if at.starts_with("at:") => (None, Some(at.to_owned())),
        Some(t) => (Some(t.to_owned()), None),
        None => (None, None),
    };
    // The view first, so what arrives meanwhile is shown in it.
    c.views.borrow_mut().insert(key.to_owned(), View { room: room.clone(), thread: thread.clone(), special: special.clone(), items: vec![], pagination: "idle", window: 40, memo: Default::default() });
    c.ensure_loaded(&room).await?;
    match special.as_deref() {
        Some("pinned") => {
            let pinned: Vec<String> = c.with_room(&room, |r| r.rec.state_content("m.room.pinned_events", "").and_then(|p| p["pinned"].as_array().map(|a| a.iter().filter_map(|x| x.as_str().map(str::to_owned)).collect()))).flatten().unwrap_or_default();
            // All at once: each one not stored is a request.
            let fetches = pinned.iter().take(100).map(|id| relations::fetch_event(c, &room, id));
            let events: Vec<_> = futures_util::future::join_all(fetches).await.into_iter().filter_map(|r| r.ok()).collect();
            c.detached.borrow_mut().insert(key.to_owned(), paginate::Detached { events, reached_start: false, reached_end: true, ..Default::default() });
        }
        Some(at) => {
            let d = paginate::context(c, &room, &at[3..]).await?;
            c.detached.borrow_mut().insert(key.to_owned(), d);
        }
        None => {
            if let Some(t) = &thread {
                let _ = relations::fetch_event(c, &room, t).await;
                let c2 = c.clone();
                let (r2, t2) = (room.clone(), t.clone());
                js::spawn(async move {
                    let _ = paginate::thread_back(&c2, &r2, &t2, 50).await;
                });
            } else {
                c.subscribed.borrow_mut().insert(room.clone());
                sync::wake();
                // Nothing stored at all: a page now, rather than wait for sync.
                let empty = c.with_room(&room, |r| !r.rec.reached_start && r.events().is_empty()).unwrap_or(false);
                if empty {
                    let c2 = c.clone();
                    let r2 = room.clone();
                    let k2 = key.to_owned();
                    js::spawn(async move {
                        timeline::set_pagination(&c2, &k2, "loading");
                        let done = paginate::back(&c2, &r2, 30).await.unwrap_or(false);
                        timeline::set_pagination(&c2, &k2, if done { "start" } else { "idle" });
                    });
                }
            }
        }
    }
    let items = timeline::items(c, c.views.borrow().get(key).expect("inserted above"));
    if let Some(v) = c.views.borrow_mut().get_mut(key) {
        v.items = items;
    }
    timeline::snapshot(c, key);
    recovery::fetch_missing(c);
    Ok(())
}

pub fn unsubscribe(c: &Client, topic: &str) {
    let Some(key) = topic.strip_prefix("timeline:") else { return };
    let removed = c.views.borrow_mut().remove(key);
    c.detached.borrow_mut().remove(key);
    if let Some(v) = removed
        && v.thread.is_none()
        && v.special.is_none()
        && !c.views.borrow().values().any(|o| o.room == v.room && o.thread.is_none() && o.special.is_none())
    {
        c.subscribed.borrow_mut().remove(&v.room);
    }
}
