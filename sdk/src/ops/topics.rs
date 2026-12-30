//! Opening and closing timelines. A timeline is opened by its first watcher and closed by its
//! last. While it loads there's a view of kind `Opening`; a load that finishes late may leave
//! what it read in the store, but can't take the place of a later opening.
use crate::client::{Client, View, ViewKind};
use crate::error::Result;
use crate::timeline::{self, Pagination, item::Item, paginate, relations};
use futures_util::{StreamExt, stream};

struct Opening {
    key: String,
    room: String,
    detail: Option<String>,
    token: u64,
}

impl Opening {
    fn reserve(c: &Client, key: &str) -> Result<Self> {
        let (room, detail) = key
            .split_once('|')
            .map_or((key, None), |(r, s)| (r, Some(s)));
        c.require_room(room)?;
        let token = timeline::next_opening();
        let view = View {
            subscription: token,
            room: room.to_owned(),
            kind: ViewKind::Opening,
            items: Vec::new(),
            dirty: true,
            watchers: 1,
            failed: None,
            pagination: Pagination::Idle,
            window: usize::MAX,
            from: i64::MIN,
            projection: Default::default(),
        };
        c.views.borrow_mut().insert(key.to_owned(), view);
        Ok(Self { key: key.to_owned(), room: room.to_owned(), detail: detail.map(str::to_owned), token })
    }

    fn current(&self, c: &Client) -> bool {
        c.subscription(&self.key) == Some(self.token)
    }

    async fn load(&self, c: &Client) -> Result<ViewKind> {
        let _lease = c.ensure_loaded(&self.room).await?;
        Ok(match self.detail.as_deref() {
            None => {
                let from = crate::pages::live_end(c, &self.room).await?;
                if let Some(view) = c.views.borrow_mut().get_mut(&self.key) {
                    view.from = from;
                }
                ViewKind::Room
            }
            Some("pinned") => {
                let ids = c
                    .with_room(&self.room, |r| {
                        r.rec.state_content("m.room.pinned_events", "")
                    })
                    .flatten()
                    .and_then(|p| serde_json::from_value::<Vec<String>>(p["pinned"].clone()).ok())
                    .unwrap_or_default();
                let events = stream::iter(ids.iter().take(100))
                    .map(|id| relations::fetch_event(c, &self.room, id))
                    .buffered(4)
                    .take_while(|_| futures_util::future::ready(self.current(c)))
                    .filter_map(|result| futures_util::future::ready(result.ok()))
                    .collect()
                    .await;
                ViewKind::Pinned(events)
            }
            Some(root) => ViewKind::Thread(root.to_owned()),
        })
    }

    fn publish(self, c: &Client, kind: ViewKind) {
        let token = self.token;
        let (room, key) = (self.room, self.key);
        let thread = match &kind {
            ViewKind::Thread(root) => Some(root.clone()),
            _ => None,
        };
        let main = matches!(kind, ViewKind::Room);
        if let Some(view) = c.views.borrow_mut().get_mut(&key) {
            view.kind = kind;
            view.dirty = true;
        }
        c.feeds.wake(&format!("timeline:{key}"));
        if c.stopped.get() {
            return;
        }
        let client = c.clone();
        if main {
            // Its history is brought in before any other's.
            crate::history::prefer(c, &room);
            let empty = c
                .with_room(&room, |r| {
                    r.events().is_empty() && !timeline::chunks::complete(&r.rec)
                })
                .unwrap_or(false);
            let added = c.subscribed.borrow_mut().insert(room.clone());
            if !empty && !added {
                return;
            }
            c.runtime.clone().spawn(async move {
                // A keyboard sweep can pass several rooms in a frame. Publish
                // each locally and ask the server only for the surviving view.
                if !empty {
                    crate::rt::sleep(32).await;
                }
                if client.subscription(&key) != Some(token) {
                    return;
                }
                client.runtime.wake();
                if !empty {
                    return;
                }
                timeline::set_pagination(&client, &key, Pagination::Loading);
                let nothing = || client.with_room(&room, |r| r.events().is_empty() && !timeline::chunks::complete(&r.rec)).unwrap_or(false);
                while nothing() && crate::history::streamed(&client, &room).await {}
                let start = if nothing() {
                    paginate::back(&client, &room, 30).await.unwrap_or(false)
                } else {
                    client.with_room(&room, |r| timeline::chunks::complete(&r.rec)).unwrap_or(false)
                };
                if client.subscription(&key) == Some(token) {
                    timeline::set_pagination(&client, &key, if start { Pagination::Start } else { Pagination::Idle });
                }
            });
        } else if let Some(root) = thread {
            c.runtime.clone().spawn(async move {
                if client.subscription(&key) != Some(token) {
                    return;
                }
                let _ = relations::fetch_event(&client, &room, &root).await;
                if client.subscription(&key) != Some(token) {
                    return;
                }
                client.refresh(&std::collections::BTreeSet::from([room.clone()]));
                // All of it is here, unless the chat's history is still on its way.
                let _ = paginate::thread_stored(&client, &room, &root).await;
                let here = || client.with_room(&room, |r| timeline::chunks::complete(&r.rec)).unwrap_or(true);
                while client.subscription(&key) == Some(token) && !here() {
                    if !matches!(paginate::thread_back(&client, &room, &root, 128).await, Ok(false)) {
                        break;
                    }
                }
            });
        }
    }
}

/// Answers which opening it is, to close it with.
pub fn watch(c: &Client, key: &str) -> Result<u64> {
    if let Some(view) = c.views.borrow_mut().get_mut(key).filter(|v| v.failed.is_none()) {
        view.watchers += 1;
        return Ok(view.subscription);
    }
    #[cfg(target_arch = "wasm32")]
    crate::history::navigating(c);
    let opening = Opening::reserve(c, key)?;
    let token = opening.token;
    let c = c.clone();
    c.runtime.clone().spawn(async move {
        let output = opening.load(&c).await;
        if !opening.current(&c) {
            return c.park([opening.room.as_str()]);
        }
        match output {
            Ok(kind) => opening.publish(&c, kind),
            Err(e) => {
                if let Some(view) = c.views.borrow_mut().get_mut(&opening.key) {
                    view.failed = Some(e);
                }
                c.feeds.wake(&format!("timeline:{}", opening.key));
            }
        }
    });
    Ok(token)
}

pub fn unwatch(c: &Client, key: &str, opening: u64) {
    let last = c.views.borrow_mut().get_mut(key).filter(|v| v.subscription == opening).is_some_and(|v| {
        v.watchers = v.watchers.saturating_sub(1);
        v.watchers == 0
    });
    if !last {
        return;
    }
    let Some(view) = c.views.borrow_mut().remove(key) else {
        return;
    };
    if key == view.room {
        c.subscribed.borrow_mut().remove(key);
        crate::pages::forget(c, key);
    }
    if let ViewKind::Thread(root) = view.kind {
        c.threads.borrow_mut().remove(&root);
    }
    c.park([&*view.room]);
}

/// Who's typing in a room, as its topic has it from now on.
pub fn typing(c: &Client, room: &str) {
    let names = c.with_room(room, |r| r.typing.clone()).unwrap_or_default();
    c.feeds.set(&format!("typing:{room}"), serde_json::json!(names).to_string());
}

/// A disposable local projection. It never reserves a topic, joins sync,
/// backfills history, sends a receipt or publishes a snapshot. A foreground
/// open always owns its own version and authoritative read position.
pub async fn preview(c: &Client, room: &str) -> Result<Vec<Item>> {
    #[cfg(target_arch = "wasm32")]
    crate::rt::background().await;
    if c.stopped.get() || c.views.borrow().contains_key(room) {
        return Ok(vec![]);
    }
    let _lease = c.ensure_loaded(room).await?;
    let mut view = View {
        subscription: 0,
        room: room.to_owned(),
        kind: ViewKind::Room,
        items: Vec::new(),
        dirty: true,
        watchers: 0,
        failed: None,
        pagination: Pagination::Idle,
        window: 12,
        from: i64::MIN,
        projection: Default::default(),
    };
    Ok(timeline::items(c, &mut view))
}
