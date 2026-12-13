//! Detached history. Cursor movement, ordering and deduplication belong to the
//! window. The room's live pagination state is never changed by a jump.
use super::{absorb_members, messages};
use crate::client::{Client, ViewKind};
use crate::error::{Error, Result};
use crate::model::{Ev, EvRecord, Event};
use crate::timeline::{chunks, shown};
use crate::{api, crypto};
use serde_json::Value;
use std::collections::{BTreeSet, HashSet};
use std::rc::Rc;

#[derive(Clone, PartialEq)]
enum Cursor {
    Stored {
        lo: i64,
        hi: i64,
        back: Option<String>,
    },
    Remote(String),
}

#[derive(Default)]
struct Edge {
    next: Option<Cursor>,
    consumed: HashSet<String>,
}

impl Edge {
    fn advance(&mut self, from: &Cursor, next: Option<Cursor>) {
        if let Cursor::Remote(token) = from {
            self.consumed.insert(token.clone());
        }
        self.next = next.filter(|cursor| match cursor {
            Cursor::Remote(t) => !t.is_empty() && !self.consumed.contains(t),
            Cursor::Stored { .. } => true,
        });
    }
}

pub struct Context {
    pub target: String,
    pub events: Vec<Ev>,
    seen: HashSet<String>,
    edges: [Edge; 2],
}

impl Context {
    pub fn at_start(&self) -> bool {
        self.edges[0].next.is_none()
    }

    fn merge(&mut self, events: Vec<Event>, forward: bool) -> std::ops::Range<usize> {
        let old = self.events.len();
        self.events.extend(
            events
                .into_iter()
                .filter(|e| self.seen.insert(e.event_id.clone()))
                .map(Rc::new),
        );
        if forward {
            return old..self.events.len();
        }
        let count = self.events.len() - old;
        if count > 0 {
            self.events.rotate_right(count);
        }
        0..count
    }

    fn new(
        target: &str,
        events: Vec<Event>,
        before: Option<Cursor>,
        after: Option<Cursor>,
    ) -> Result<Self> {
        let mut window = Self {
            target: target.to_owned(),
            events: Vec::new(),
            seen: HashSet::new(),
            edges: [before, after].map(|next| Edge {
                next,
                ..Edge::default()
            }),
        };
        window.merge(events, true);
        if !window.seen.contains(target) {
            return Err(Error::invalid("Missing history target"));
        }
        Ok(window)
    }
}

fn token(v: &Value) -> Option<Cursor> {
    v.as_str()
        .filter(|s| !s.is_empty())
        .map(|s| Cursor::Remote(s.to_owned()))
}

fn stored(lo: i64, hi: i64, back: Option<String>) -> Option<Cursor> {
    if lo < hi {
        Some(Cursor::Stored { lo, hi, back })
    } else {
        back.map(Cursor::Remote)
    }
}

// Only the connected suffix has a known path all the way to the present.
// An older island separated by any missing sync must use /context instead.
async fn local(c: &Client, room: &str, target: &str) -> Result<Option<Context>> {
    let Some(&seq) = c
        .store
        .positions(room, vec![target.to_owned()])
        .await?
        .get(target)
    else {
        return Ok(None);
    };
    let Some(rec) = c.store.room(room).await? else {
        return Ok(None);
    };
    let Some(last) = rec.chunks.last() else {
        return Ok(None);
    };
    let lo = chunks::shown_from(&rec);
    if seq < lo || seq >= last.hi {
        return Ok(None);
    }
    let back = chunks::next_to_fill(&rec).and_then(|i| rec.chunks[i].back.clone());
    let mut rows = c.store.history_range(room, lo, seq, false, 24).await?;
    let mut rest = c.store.history_range(room, seq, last.hi, true, 25).await?;
    if rest.first().map(|r| r.seq) != Some(seq) {
        return Ok(None);
    }
    rows.append(&mut rest);
    let before = stored(lo, rows[0].seq, back);
    let after = stored(rows.last().unwrap().seq + 1, last.hi, None);
    let events = rows.into_iter().filter_map(Event::parse).collect();
    Ok(Context::new(target, events, before, after).ok())
}

async fn remote(c: &Client, room: &str, target: &str) -> Result<Context> {
    let path = format!(
        "/_matrix/client/v3/rooms/{}/context/{}?limit=48&filter=%7B%22lazy_load_members%22%3Atrue%7D",
        api::encode(room),
        api::encode(target)
    );
    let v = c.api.get(&path).await?;
    if v["event"]["event_id"].as_str() != Some(target) {
        return Err(Error::invalid("Wrong history target"));
    }
    let neighbours = |name: &str| {
        v[name]
            .as_array()
            .into_iter()
            .flatten()
            .filter(|e| e["event_id"].as_str() != Some(target))
    };
    let ordered = neighbours("events_before")
        .rev()
        .chain(std::iter::once(&v["event"]))
        .chain(neighbours("events_after"));
    let mut events = Vec::new();
    for (k, raw) in ordered.enumerate() {
        let mut record = EvRecord {
            seq: k as i64,
            raw: raw.to_string(),
            clear: None,
            shield: None,
            utd: None,
            txn: None,
            redacted_by: None,
        };
        crypto::decrypt_record(c, room, &mut record).await;
        if let Some(event) = Event::parse(record) {
            events.push(event);
        }
    }
    absorb_members(
        c,
        room,
        v["state"].as_array().map(Vec::as_slice).unwrap_or(&[]),
    );
    Context::new(target, events, token(&v["start"]), token(&v["end"]))
}

async fn edits<'a>(
    c: &Client,
    room: &str,
    events: impl Iterator<Item = &'a Event>,
) -> Result<Vec<Event>> {
    let targets = events
        .filter(|e| shown(e))
        .map(|e| e.event_id.clone())
        .collect();
    c.store.message_edits(room, targets).await
}

pub async fn context(c: &Client, room: &str, target: &str) -> Result<Context> {
    let mut window = match local(c, room, target).await {
        Ok(Some(window)) => window,
        _ => remote(c, room, target).await?,
    };
    let revisions = edits(c, room, window.events.iter().map(Rc::as_ref)).await?;
    window.merge(revisions, true);
    Ok(window)
}

struct Batch {
    events: Vec<Event>,
    next: Option<Cursor>,
    state: Vec<Value>,
}

async fn fetch(
    c: &Client,
    room: &str,
    cursor: &Cursor,
    forward: bool,
    limit: u32,
) -> Result<Batch> {
    let (rows, next, state) = match cursor {
        Cursor::Remote(token) => {
            let mut page = messages(
                c,
                room,
                Some(token),
                if forward { "f" } else { "b" },
                limit,
                false,
            )
            .await?;
            if !forward {
                page.events.reverse();
            }
            (page.events, page.end.map(Cursor::Remote), page.state)
        }
        Cursor::Stored { lo, hi, back } => {
            let rows = c
                .store
                .history_range(room, *lo, *hi, forward, limit)
                .await?;
            let next = if forward {
                rows.last().and_then(|r| stored(r.seq + 1, *hi, None))
            } else {
                stored(*lo, rows.first().map_or(*lo, |r| r.seq), back.clone())
            };
            (rows, next, Vec::new())
        }
    };
    let mut events: Vec<_> = rows.into_iter().filter_map(Event::parse).collect();
    let revisions = edits(c, room, events.iter()).await?;
    events.extend(revisions);
    Ok(Batch {
        events,
        next,
        state,
    })
}

pub async fn detached(
    c: &Client,
    room: &str,
    key: &str,
    forward: bool,
    limit: u32,
) -> Result<bool> {
    let Some(subscription) = c.subscription(key) else {
        return Ok(true);
    };
    let side = forward as usize;
    // Bound a request through arbitrarily long runs of invisible events.
    // Both clients recheck the edges when the request completes.
    for _ in 0..8 {
        let cursor = {
            let views = c.views.borrow();
            let Some(ViewKind::Around(w)) = views.get(key).map(|v| &v.kind) else {
                return Ok(true);
            };
            let Some(cursor) = w.edges[side].next.clone() else {
                return Ok(true);
            };
            cursor
        };
        let page = fetch(c, room, &cursor, forward, limit.max(1)).await?;
        if c.subscription(key) != Some(subscription) {
            return Ok(true);
        }
        let (visible, done) = {
            let mut views = c.views.borrow_mut();
            let Some(ViewKind::Around(w)) = views.get_mut(key).map(|v| &mut v.kind) else {
                return Ok(true);
            };
            if w.edges[side].next.as_ref() != Some(&cursor) {
                return Ok(w.edges[side].next.is_none());
            }
            w.edges[side].advance(&cursor, page.next);
            let added = w.merge(page.events, forward);
            let ignored = &c.derived().ignored;
            let visible = w.events[added]
                .iter()
                .any(|e| shown(e) && e.thread_root().is_none() && !ignored.contains(&e.sender));
            (visible, w.edges[side].next.is_none())
        };
        absorb_members(c, room, &page.state);
        if visible || done {
            c.refresh(&BTreeSet::from([room.to_owned()]));
            return Ok(done);
        }
    }
    c.refresh(&BTreeSet::from([room.to_owned()]));
    Ok(false)
}
