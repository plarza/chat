//! Older history: the newest hole in a room's timeline first, then before its oldest event.
//! Threads page through their replies, and windows around one event page both ways.

use std::collections::{BTreeSet, HashSet};
use std::rc::Rc;

use serde_json::Value;

use crate::client::Client;
use crate::error::Result;
use crate::model::{EvRecord, Event, Ev};
use crate::{api, crypto};

pub struct Page {
    pub events: Vec<EvRecord>,
    pub end: Option<String>,
    pub state: Vec<Value>,
}

/// One `/messages` page from `from` (newest first going back), decrypted.
pub async fn messages(c: &Client, room: &str, from: Option<&str>, dir: &str, limit: u32) -> Result<Page> {
    messages_with(c, room, from, dir, limit, false).await
}

pub async fn messages_with(c: &Client, room: &str, from: Option<&str>, dir: &str, limit: u32, low: bool) -> Result<Page> {
    let mut path = format!("/_matrix/client/v3/rooms/{}/messages?dir={dir}&limit={limit}", api::encode(room));
    if let Some(f) = from {
        path.push_str(&format!("&from={}", api::encode(f)));
    }
    // Members of who wrote, as sync gives them.
    path.push_str("&filter=%7B%22lazy_load_members%22%3Atrue%7D");
    let v = if low { c.api.get_low(&path).await? } else { c.api.get(&path).await? };
    let mut events = Vec::new();
    for e in v["chunk"].as_array().into_iter().flatten() {
        let mut rec = EvRecord { seq: 0, raw: e.to_string(), clear: None, shield: None, utd: None, txn: None, redacted_by: None };
        crypto::decrypt_record(c, room, &mut rec).await;
        events.push(rec);
    }
    let end = v["end"].as_str().map(str::to_owned).filter(|e| Some(e.as_str()) != from);
    let state = v["state"].as_array().cloned().unwrap_or_default();
    Ok(Page { events, end, state })
}

fn absorb_members(c: &Client, room: &str, state: &[Value]) {
    c.with_room_mut(room, |r| {
        for e in state {
            if e["type"] == "m.room.member"
                && let Some(k) = e["state_key"].as_str()
                && !r.rec.state.get("m.room.member").is_some_and(|m| m.contains_key(k))
            {
                r.rec.set_state("m.room.member", k, e.to_string());
                r.dirty = true;
            }
        }
    });
}

pub fn insert_sorted(events: &mut Vec<Ev>, ev: Ev) {
    let i = events.partition_point(|e| e.rec.seq < ev.rec.seq);
    events.insert(i, ev);
}

/// One page back in a room's main timeline, shown at once.
pub async fn back(c: &Client, room: &str, limit: u32) -> Result<bool> {
    back_with(c, room, limit, true, false).await
}

/// The same, for reading ahead in the background: the UI is shown it only when the room is open.
pub async fn back_quietly(c: &Client, room: &str, limit: u32) -> Result<bool> {
    back_with(c, room, limit, false, true).await
}

/// A page back for background work (a preview to find), shown, at low priority.
pub async fn back_low(c: &Client, room: &str, limit: u32) -> Result<bool> {
    back_with(c, room, limit, true, true).await
}

fn show(c: &Client, room: &str, show: bool) {
    if show || c.views.borrow().values().any(|v| v.room == room) {
        let mut set = BTreeSet::new();
        set.insert(room.to_owned());
        c.refresh(&set);
    }
}

async fn back_with(c: &Client, room: &str, limit: u32, shown: bool, low: bool) -> Result<bool> {
    c.ensure_loaded(room).await?;
    // Older events stored but not in memory: those first, so nothing is skipped.
    if load_older(c, room).await? {
        show(c, room, shown);
        return Ok(false);
    }
    let (gap, prev, reached) = c
        .with_room(room, |r| (r.rec.gaps.iter().max_by_key(|g| g.before_seq).cloned(), r.rec.prev_batch.clone(), r.rec.reached_start))
        .unwrap_or((None, None, true));
    if let Some(gap) = gap {
        fill_gap(c, room, gap, limit, shown, low).await?;
        return Ok(false);
    }
    if reached {
        return Ok(true);
    }
    let page = messages_with(c, room, prev.as_deref(), "b", limit, low).await?;
    absorb_members(c, room, &page.state);
    let done = c
        .with_room_mut(room, |r| {
            let known: HashSet<String> = r.events().iter().map(|e| e.event_id.clone()).collect();
            let mut seq = r.rec.first_seq;
            let events = r.events.get_or_insert_with(Vec::new);
            let mut fresh = Vec::new();
            for mut rec in page.events {
                if crate::sync::event_id_of(&rec.raw).is_some_and(|id| known.contains(&id)) {
                    continue;
                }
                seq -= 1;
                rec.seq = seq;
                if let Some(ev) = Event::parse(rec.clone()) {
                    // What it finds counts for where the room sorts: a room whose newest events
                    // are reactions sorted as if nothing had been said in it.
                    if crate::sync::bumps(&ev) {
                        r.rec.activity = r.rec.activity.max(ev.ts);
                    }
                    insert_sorted(events, Rc::new(ev));
                    fresh.push(rec);
                }
            }
            r.rec.first_seq = seq;
            r.rec.prev_batch = page.end.clone();
            r.rec.reached_start = page.end.is_none();
            r.unsaved.extend(fresh);
            r.dirty = true;
            r.rec.reached_start
        })
        .unwrap_or(true);
    c.persist(crate::store::Batch::default(), false).await?;
    show(c, room, shown);
    Ok(done)
}

/// Loads stored events older than those in memory; answers whether there were any.
pub async fn load_older(c: &Client, room: &str) -> Result<bool> {
    let Some((first, stored_first)) = c.with_room(room, |r| r.events().first().map(|e| (e.rec.seq, r.rec.first_seq))).flatten() else { return Ok(false) };
    if first <= stored_first {
        return Ok(false);
    }
    let recs = c.store.events_before(room, first, 200).await?;
    if recs.is_empty() {
        return Ok(false);
    }
    c.with_room_mut(room, |r| {
        let mut older: Vec<Ev> = recs.into_iter().filter_map(Event::parse).map(Rc::new).collect();
        if let Some(evs) = r.events.as_mut() {
            older.retain(|e| evs.first().is_none_or(|f| e.rec.seq < f.rec.seq));
            older.append(evs);
            *evs = older;
        }
    });
    Ok(true)
}

async fn fill_gap(c: &Client, room: &str, gap: crate::model::Gap, limit: u32, shown: bool, low: bool) -> Result<()> {
    let page = match &gap.token {
        Some(t) => Some(messages_with(c, room, Some(t), "b", limit, low).await?),
        None => None,
    };
    // What the older run ends with, to tell when the page reaches it.
    let older: HashSet<String> = c.store.events_before(room, gap.before_seq, 50).await?.iter().filter_map(|e| crate::sync::event_id_of(&e.raw)).collect();
    c.with_room_mut(room, |r| {
        let Some(page) = page else {
            r.rec.gaps.retain(|g| *g != gap);
            r.dirty = true;
            return;
        };
        let known: HashSet<String> = r.events().iter().map(|e| e.event_id.clone()).collect();
        let mut seq = gap.before_seq;
        let mut closed = page.end.is_none();
        let mut fresh = Vec::new();
        for mut rec in page.events {
            let id = crate::sync::event_id_of(&rec.raw).unwrap_or_default();
            if older.contains(&id) {
                closed = true;
                break;
            }
            if known.contains(&id) {
                continue;
            }
            seq -= 1;
            rec.seq = seq;
            fresh.push(rec);
        }
        let events = r.events.get_or_insert_with(Vec::new);
        for rec in &fresh {
            if let Some(ev) = Event::parse(rec.clone()) {
                if crate::sync::bumps(&ev) {
                    r.rec.activity = r.rec.activity.max(ev.ts);
                }
                insert_sorted(events, Rc::new(ev));
            }
        }
        r.rec.gaps.retain(|g| *g != gap);
        if !closed {
            r.rec.gaps.push(crate::model::Gap { before_seq: seq, token: page.end.clone() });
        }
        r.unsaved.extend(fresh);
        r.dirty = true;
    });
    absorb_members(c, room, &[]);
    c.persist(crate::store::Batch::default(), false).await?;
    show(c, room, shown);
    Ok(())
}

/// A thread's replies, fetched (a page back from `from`).
pub async fn thread_back(c: &Client, room: &str, root: &str, limit: u32) -> Result<bool> {
    let from = c.threads.borrow().get(root).and_then(|t| t.next.clone());
    if c.threads.borrow().get(root).is_some_and(|t| t.done) {
        return Ok(true);
    }
    crate::timeline::relations::fetch_event(c, room, root).await.ok();
    let mut path = format!("/_matrix/client/v1/rooms/{}/relations/{}/m.thread?dir=b&limit={limit}", api::encode(room), api::encode(root));
    if let Some(f) = &from {
        path.push_str(&format!("&from={}", api::encode(f)));
    }
    let v = c.api.get(&path).await?;
    let mut evs = Vec::new();
    for e in v["chunk"].as_array().into_iter().flatten() {
        let mut rec = EvRecord { seq: 0, raw: e.to_string(), clear: None, shield: None, utd: None, txn: None, redacted_by: None };
        crypto::decrypt_record(c, room, &mut rec).await;
        if let Some(ev) = Event::parse(rec) {
            evs.push(Rc::new(ev));
        }
    }
    let next = v["next_batch"].as_str().map(str::to_owned).filter(|n| Some(n) != from.as_ref());
    let done = next.is_none();
    {
        let mut threads = c.threads.borrow_mut();
        let t = threads.entry(root.to_owned()).or_default();
        for e in evs {
            if !t.events.iter().any(|x| x.event_id == e.event_id) {
                t.events.push(e);
            }
        }
        t.events.sort_by_key(|e| e.ts);
        t.next = next;
        t.done = done;
    }
    let mut set = BTreeSet::new();
    set.insert(room.to_owned());
    c.refresh(&set);
    Ok(done)
}

#[derive(Default)]
pub struct ThreadPages {
    pub events: Vec<Ev>,
    pub next: Option<String>,
    pub done: bool,
}

/// A window of a room's history around one event, or its pinned messages.
#[derive(Clone, Default)]
pub struct Detached {
    pub events: Vec<Ev>,
    pub start: Option<String>,
    pub end: Option<String>,
    pub reached_start: bool,
    pub reached_end: bool,
}

pub async fn context(c: &Client, room: &str, event: &str) -> Result<Detached> {
    let path = format!("/_matrix/client/v3/rooms/{}/context/{}?limit=30&filter=%7B%22lazy_load_members%22%3Atrue%7D", api::encode(room), api::encode(event));
    let v = c.api.get(&path).await?;
    let mut raws: Vec<Value> = v["events_before"].as_array().cloned().unwrap_or_default();
    raws.reverse();
    raws.push(v["event"].clone());
    raws.extend(v["events_after"].as_array().cloned().unwrap_or_default());
    absorb_members(c, room, v["state"].as_array().map(Vec::as_slice).unwrap_or(&[]));
    let mut events = Vec::new();
    for (k, e) in raws.into_iter().enumerate() {
        let mut rec = EvRecord { seq: k as i64, raw: e.to_string(), clear: None, shield: None, utd: None, txn: None, redacted_by: None };
        crypto::decrypt_record(c, room, &mut rec).await;
        if let Some(ev) = Event::parse(rec) {
            events.push(Rc::new(ev));
        }
    }
    Ok(Detached {
        events,
        start: v["start"].as_str().map(str::to_owned),
        end: v["end"].as_str().map(str::to_owned),
        reached_start: v["start"].is_null(),
        reached_end: v["end"].is_null(),
    })
}

/// Pages a detached window back (`forward` false) or forward; answers whether it reached that end.
pub async fn detached(c: &Client, room: &str, key: &str, forward: bool, limit: u32) -> Result<bool> {
    let Some(d) = c.detached.borrow().get(key).cloned() else { return Ok(true) };
    let from = if forward { d.end.clone() } else { d.start.clone() };
    if from.is_none() {
        return Ok(true);
    }
    let page = messages(c, room, from.as_deref(), if forward { "f" } else { "b" }, limit).await?;
    absorb_members(c, room, &page.state);
    let mut next = d.clone();
    let known: HashSet<String> = d.events.iter().map(|e| e.event_id.clone()).collect();
    let mut fresh: Vec<Ev> = page.events.into_iter().filter_map(Event::parse).filter(|e| !known.contains(&e.event_id)).map(Rc::new).collect();
    let reached = page.end.is_none() || fresh.is_empty();
    if forward {
        next.events.extend(fresh);
        next.end = page.end;
        next.reached_end = reached;
    } else {
        fresh.reverse();
        fresh.extend(next.events);
        next.events = fresh;
        next.start = page.end;
        next.reached_start = reached;
    }
    c.detached.borrow_mut().insert(key.to_owned(), next);
    let mut set = BTreeSet::new();
    set.insert(room.to_owned());
    c.refresh(&set);
    Ok(reached)
}
