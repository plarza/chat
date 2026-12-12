//! The topics the UI subscribes to: timelines (a room, a thread, pinned, around an event) and typing.

use crate::client::{Client, View, ViewKind};
use crate::error::{Error, Result};
use crate::timeline::{paginate, relations};
use crate::{rt, sync, timeline};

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
    // Reserve the slot before loading, so unsubscribe can cancel the in-flight request.
    let subscription = timeline::next_version();
    c.views.borrow_mut().insert(key.to_owned(), View { subscription, room: room.clone(), kind: ViewKind::Opening, items: vec![], version: 0, pagination: "idle", window: 40, projection: Default::default() });
    let opened: Result<ViewKind> = async {
        c.ensure_loaded(&room).await?;
        Ok(match rest.as_deref() {
            None => ViewKind::Room,
            Some("pinned") => {
                let pinned: Vec<String> = c.with_room(&room, |r| r.rec.state_content("m.room.pinned_events", "").and_then(|p| p["pinned"].as_array().map(|a| a.iter().filter_map(|x| x.as_str().map(str::to_owned)).collect()))).flatten().unwrap_or_default();
                let fetches = pinned.iter().take(100).map(|id| relations::fetch_event(c, &room, id));
                let events = futures_util::future::join_all(fetches).await.into_iter().filter_map(Result::ok).collect();
                ViewKind::Pinned(events)
            }
            Some(at) if at.starts_with("at:") => ViewKind::Around(paginate::context(c, &room, &at[3..]).await?),
            Some(root) => {
                let _ = relations::fetch_event(c, &room, root).await;
                ViewKind::Thread(root.to_owned())
            }
        })
    }.await;
    if c.subscription(key) != Some(subscription) {
        return Ok(());
    }
    let kind = opened.inspect_err(|_| unsubscribe(c, topic))?;
    if let ViewKind::Thread(root) = &kind {
        let root = root.clone();
        let c = c.clone();
        let room = room.clone();
        rt::spawn(async move {
            let _ = paginate::thread_back(&c, &room, &root, 50).await;
        });
    } else if matches!(kind, ViewKind::Room) {
        c.subscribed.borrow_mut().insert(room.clone());
        sync::wake();
        // Nothing stored at all: a page now, rather than wait for sync.
        let empty = c.with_room(&room, |r| !timeline::chunks::complete(&r.rec) && r.events().is_empty()).unwrap_or(false);
        if empty {
            let c = c.clone();
            let key = key.to_owned();
            rt::spawn(async move {
                if c.subscription(&key) != Some(subscription) {
                    return;
                }
                timeline::set_pagination(&c, &key, "loading");
                let done = paginate::back(&c, &room, 30).await.unwrap_or(false);
                if c.subscription(&key) == Some(subscription) {
                    timeline::set_pagination(&c, &key, if done { "start" } else { "idle" });
                }
            });
        }
    }
    if let Some(v) = c.views.borrow_mut().get_mut(key) {
        v.kind = kind;
        v.items = timeline::items(c, v);
    }
    timeline::snapshot(c, key);
    Ok(())
}

pub fn unsubscribe(c: &Client, topic: &str) {
    let Some(key) = topic.strip_prefix("timeline:") else { return };
    let Some(view) = c.views.borrow_mut().remove(key) else { return };
    if key == view.room {
        c.subscribed.borrow_mut().remove(key);
    }
    // Pagination can leave thousands of events in memory. Keep just the preview tail
    // when the last room, thread or detached view closes. Older pages remain on disk.
    if !c.views.borrow().values().any(|v| v.room == view.room) {
        c.with_room_mut(&view.room, |r| r.trim(crate::client::TAIL));
    }
}
