//! What the screens watch. A `Feed` is one watcher's: it knows what that watcher was last given,
//! and its next update is the difference to how things are when it asks. Nothing is worked out in
//! between, so a busy screen gets one update for many changes and a hidden one costs nothing.
//!
//! | Topic | View 0 | View 1 |
//! |---|---|---|
//! | `rooms` | the chat list | whether it's all there |
//! | `spaces` | the spaces you're in | |
//! | `timeline:<room>`, `timeline:<room>|<thread root, pinned or at:event>` | its rows, of a room those after its pages | whether it's loading, what was read up to, its first live page, whether all of its history is here |
//! | `pages:<room>` | which pages of it changed since the last look | |
//! | `session`, `crypto`, `verification`, `settings`, `history`, `typing:<room>` | one row: the state, as JSON | |
//! | `events` | what happened since the last look, each a name and JSON | |

use std::cell::{Cell, RefCell};
use std::collections::{BTreeMap, BTreeSet, VecDeque};
use std::rc::{Rc, Weak};

use aza_store::Change;
use futures_channel::oneshot;

use crate::client::{Client, Inner, ViewKind};
use crate::error::{Error, Result};
use crate::ops::topics;
use crate::room::{Summary, spaces};
use crate::rows::{self, Cells, Shown};
use crate::timeline::{self, Pagination, item::Item};

/// Who waits, by topic; the states as they are; and events nobody has taken.
#[derive(Default)]
pub struct Feeds {
    waiting: RefCell<BTreeMap<String, Vec<oneshot::Sender<()>>>>,
    states: RefCell<BTreeMap<String, Rc<str>>>,
    events: RefCell<VecDeque<Happened>>,
}

pub struct Happened(String, String);

impl Shown for Happened {
    const COLUMNS: usize = 2;
    fn put(&self, r: &mut Cells) {
        r.text(&self.0);
        r.text(&self.1);
    }
}

/// A page that isn't what it was; -1 for every one.
struct Changed(i64);

impl Shown for Changed {
    const COLUMNS: usize = 1;
    fn put(&self, r: &mut Cells) {
        r.int(self.0.max(-1));
    }
}

struct State<'a>(&'a str);

impl Shown for State<'_> {
    const COLUMNS: usize = 1;
    fn put(&self, r: &mut Cells) {
        r.text(self.0);
    }
}

/// Events kept for a watcher that isn't looking: a call's, and the end of the session.
const EVENTS: usize = 4096;

impl Feeds {
    pub fn wake(&self, topic: &str) {
        for w in self.waiting.borrow_mut().remove(topic).unwrap_or_default() {
            let _ = w.send(());
        }
    }

    fn wake_all(&self) {
        let all = self.waiting.take();
        for w in all.into_values().flatten() {
            let _ = w.send(());
        }
    }

    pub fn set(&self, topic: &str, json: String) {
        let same = self.states.borrow().get(topic).is_some_and(|s| **s == *json);
        if !same {
            self.states.borrow_mut().insert(topic.to_owned(), json.into());
            self.wake(topic);
        }
    }

    pub fn event(&self, name: impl Into<String>, json: String) {
        let mut events = self.events.borrow_mut();
        if events.len() == EVENTS {
            events.pop_front();
        }
        events.push_back(Happened(name.into(), json));
        drop(events);
        self.wake("events");
    }

    async fn wait(&self, topic: &str) {
        let (tx, rx) = oneshot::channel();
        {
            let mut waiting = self.waiting.borrow_mut();
            let all = waiting.entry(topic.to_owned()).or_default();
            all.retain(|w| !w.is_canceled());
            all.push(tx);
        }
        let _ = rx.await;
    }
}

enum Shows {
    Rooms(Vec<Rc<Summary>>, Option<bool>),
    Spaces(Option<Vec<Rc<spaces::Space>>>),
    Timeline { key: String, opening: u64, items: Vec<Item>, about: Option<(Pagination, Option<String>, i64, bool)> },
    Pages(Rc<RefCell<BTreeSet<i64>>>),
    State(Option<Rc<str>>),
    Events,
}

pub struct Feed {
    client: Weak<Inner>,
    topic: String,
    shows: RefCell<Shows>,
    first: Cell<bool>,
    ended: Cell<bool>,
}

impl Feed {
    pub fn open(c: &Client, topic: &str) -> Result<Feed> {
        let shows = match topic {
            "rooms" => Shows::Rooms(vec![], None),
            "spaces" => Shows::Spaces(None),
            "events" => Shows::Events,
            _ => match topic.strip_prefix("timeline:") {
                Some(key) => {
                    let opening = topics::watch(c, key)?;
                    Shows::Timeline { key: key.to_owned(), opening, items: vec![], about: None }
                }
                None => {
                    if let Some(room) = topic.strip_prefix("typing:") {
                        topics::typing(c, room);
                    }
                    match topic.strip_prefix("pages:") {
                        Some(room) => Shows::Pages(c.pages.tell(room)),
                        None => Shows::State(None),
                    }
                }
            },
        };
        Ok(Feed { client: Rc::downgrade(c), topic: topic.to_owned(), shows: shows.into(), first: true.into(), ended: false.into() })
    }

    /// Waits until there's something new, and answers it. Nothing once the account is closed.
    pub async fn next(&self, js: bool) -> Result<Option<Vec<u8>>> {
        loop {
            let Some(c) = self.client.upgrade().filter(|_| !self.ended.get()) else { return Ok(None) };
            let changes = self.changes(&c, js)?;
            if !changes.is_empty() {
                return Ok(Some(rows::encode(changes, self.first.replace(false), js)));
            }
            if c.runtime.is_closed() {
                return Ok(None);
            }
            let feeds = c.feeds.clone();
            drop(c);
            feeds.wait(&self.topic).await;
        }
    }

    fn changes(&self, c: &Client, js: bool) -> Result<Vec<Change>> {
        let mut out = Vec::new();
        match &mut *self.shows.borrow_mut() {
            Shows::Rooms(shown, about) => {
                let list = c.list.borrow();
                let loaded = Some(c.list_loaded.get());
                out.extend(rows::change(shown, &list.order, js));
                shown.clone_from(&list.order);
                if *about != loaded {
                    out.push(rows::about(js, 1, |r| r.int(c.list_loaded.get().into())));
                    *about = loaded;
                }
            }
            Shows::Spaces(shown) => {
                let now = spaces::list(c);
                match shown {
                    None => out.push(rows::whole(&now.iter().map(|s| (**s).clone()).collect::<Vec<_>>(), js)),
                    Some(shown) => out.extend(rows::change(shown, &now, js)),
                }
                *shown = Some(now);
            }
            Shows::Timeline { key, items, about, .. } => {
                timeline::current(c, key);
                let views = c.views.borrow();
                let Some(view) = views.get(key.as_str()) else { return Err(Error::Cancelled) };
                if let Some(e) = &view.failed {
                    return Err(e.clone());
                }
                if matches!(view.kind, ViewKind::Opening) {
                    return Ok(out);
                }
                out.extend(rows::change(items, &view.items, js));
                items.clone_from(&view.items);
                // Said even when its message is outside the window shown.
                let read = c.with_room(&view.room, |r| r.rec.account_data.get("m.fully_read").and_then(|x| x["event_id"].as_str()).map(str::to_owned)).flatten();
                // Said once it's stored: pages are read from there, and the last of them may still be on its way in.
                let first = crate::store::pages::page_of(view.from) << 8;
                let whole = c.with_room(&view.room, |r| timeline::chunks::complete(&r.rec) && !r.pending().any(|e| e.rec.seq < first)).unwrap_or(true);
                let now = Some((view.pagination, read, crate::store::pages::page_of(view.from), whole));
                if *about != now {
                    let (pagination, read, live, whole) = now.as_ref().expect("just made");
                    out.push(rows::about(js, 4, |r| {
                        r.int(*pagination as i64);
                        r.some(read.as_deref());
                        // JavaScript's numbers end before this: no pages at all.
                        r.int((*live).max(0));
                        r.int((*whole).into());
                    }));
                    *about = now;
                }
            }
            Shows::Pages(changed) => {
                let all: Vec<Changed> = std::mem::take(&mut *changed.borrow_mut()).into_iter().map(Changed).collect();
                if !all.is_empty() {
                    out.push(rows::whole(&all, js));
                }
            }
            Shows::State(shown) => {
                if let Some(s) = c.feeds.states.borrow().get(&self.topic)
                    && shown.as_ref() != Some(s)
                {
                    out.push(rows::whole(&[State(s)], js));
                    *shown = Some(s.clone());
                }
            }
            Shows::Events => {
                let all: Vec<Happened> = c.feeds.events.borrow_mut().drain(..).collect();
                if !all.is_empty() {
                    out.push(rows::whole(&all, js));
                }
            }
        }
        Ok(out)
    }

    /// Lets go of it, and has whoever waits on it told.
    pub fn end(&self) {
        if self.ended.replace(true) {
            return;
        }
        if let Some(c) = self.client.upgrade() {
            if let Shows::Timeline { key, opening, .. } = &*self.shows.borrow() {
                topics::unwatch(&c, key, *opening);
            }
            c.feeds.wake(&self.topic);
        }
    }
}

impl Drop for Feed {
    fn drop(&mut self) {
        self.end();
    }
}

/// Everyone who waits hears that the account is closed.
pub fn end_all(c: &Inner) {
    c.feeds.wake_all();
}
