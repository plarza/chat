//! A timeline has a short-lived reservation, then one published view. A late
//! load may populate the store but cannot replace a more recent reservation.
use crate::client::{Client, View, ViewKind};
use crate::error::Result;
use crate::timeline::{self, paginate, relations};
use futures_util::{StreamExt, stream};

struct Opening<'a> {
    key: &'a str,
    room: &'a str,
    detail: Option<&'a str>,
    token: u64,
}

impl<'a> Opening<'a> {
    fn reserve(c: &Client, key: &'a str) -> Result<Self> {
        let (room, detail) = key
            .split_once('|')
            .map_or((key, None), |(r, s)| (r, Some(s)));
        c.require_room(room)?;
        let token = timeline::next_version();
        let view = View {
            subscription: token,
            room: room.to_owned(),
            kind: ViewKind::Opening,
            items: Vec::new(),
            version: 0,
            pagination: "idle",
            window: 40,
            projection: Default::default(),
        };
        c.views.borrow_mut().insert(key.to_owned(), view);
        Ok(Self {
            key,
            room,
            detail,
            token,
        })
    }

    fn current(&self, c: &Client) -> bool {
        c.subscription(self.key) == Some(self.token)
    }

    async fn load(&self, c: &Client) -> Result<ViewKind> {
        if let Some(id) = self.detail.and_then(|s| s.strip_prefix("at:")) {
            return paginate::context(c, self.room, id)
                .await
                .map(ViewKind::Around);
        }
        let _lease = c.ensure_loaded(self.room).await?;
        Ok(match self.detail {
            None => ViewKind::Room,
            Some("pinned") => {
                let ids = c
                    .with_room(self.room, |r| {
                        r.rec.state_content("m.room.pinned_events", "")
                    })
                    .flatten()
                    .and_then(|p| serde_json::from_value::<Vec<String>>(p["pinned"].clone()).ok())
                    .unwrap_or_default();
                let events = stream::iter(ids.iter().take(100))
                    .map(|id| relations::fetch_event(c, self.room, id))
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
        let room = self.room.to_owned();
        let key = self.key.to_owned();
        let thread = match &kind {
            ViewKind::Thread(root) => Some(root.clone()),
            _ => None,
        };
        let main = matches!(kind, ViewKind::Room);
        let Some(mut view) = c.views.borrow_mut().remove(self.key) else {
            return;
        };
        view.kind = kind;
        view.items = timeline::items(c, &mut view);
        c.views.borrow_mut().insert(key.clone(), view);
        timeline::snapshot(c, self.key);
        if c.stopped.get() || !self.current(c) {
            return;
        }
        let client = c.clone();
        if main {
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
                timeline::set_pagination(&client, &key, "loading");
                let start = paginate::back(&client, &room, 30).await.unwrap_or(false);
                if client.subscription(&key) == Some(token) {
                    timeline::set_pagination(&client, &key, if start { "start" } else { "idle" });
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
                timeline::refresh(&client, &key);
                let _ = paginate::thread_back(&client, &room, &root, 50).await;
            });
        }
    }
}

pub async fn subscribe(c: &Client, topic: &str) -> Result<()> {
    if let Some(id) = topic.strip_prefix("typing:") {
        let names = c.with_room(id, |r| r.typing.clone()).unwrap_or_default();
        c.emit(topic, "snapshot", &serde_json::to_string(&names)?);
    } else if let Some(key) = topic.strip_prefix("timeline:") {
        #[cfg(target_arch = "wasm32")]
        crate::history::navigating(c);
        let opening = Opening::reserve(c, key)?;
        let output = opening.load(c).await;
        if !opening.current(c) {
            c.park([opening.room]);
            return Ok(());
        }
        match output {
            Ok(kind) => opening.publish(c, kind),
            Err(e) => {
                unsubscribe(c, topic);
                return Err(e);
            }
        }
    }
    Ok(())
}

pub fn unsubscribe(c: &Client, topic: &str) {
    let Some(key) = topic.strip_prefix("timeline:") else {
        return;
    };
    let Some(view) = c.views.borrow_mut().remove(key) else {
        return;
    };
    if key == view.room {
        c.subscribed.borrow_mut().remove(key);
    }
    if let ViewKind::Thread(root) = view.kind {
        c.threads.borrow_mut().remove(&root);
    }
    c.park([&*view.room]);
}

/// A disposable local projection. It never reserves a topic, joins sync,
/// backfills history, sends a receipt or publishes a snapshot. A foreground
/// open always owns its own version and authoritative read position.
pub async fn preview(c: &Client, room: &str) -> Result<String> {
    #[cfg(target_arch = "wasm32")]
    crate::rt::background().await;
    if c.stopped.get() || c.views.borrow().contains_key(room) {
        return Ok("[]".into());
    }
    let _lease = c.ensure_loaded(room).await?;
    let mut view = View {
        subscription: 0,
        room: room.to_owned(),
        kind: ViewKind::Room,
        items: Vec::new(),
        version: 0,
        pagination: "idle",
        window: 12,
        projection: Default::default(),
    };
    let items = timeline::items(c, &mut view);
    Ok(timeline::diff::snapshot(&items))
}
