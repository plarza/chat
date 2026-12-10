//! Older history: the newest hole in a room's timeline first, then before its oldest event.
//! Threads page through their replies, and windows around one event page both ways.

use std::collections::{BTreeSet, HashMap, HashSet};
use std::rc::Rc;

use serde_json::Value;

use crate::client::Client;
use crate::error::Result;
use crate::model::{EvRecord, Event, Ev};
use crate::{api, crypto};
use crate::timeline::chunks;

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

/// Where these events already are in a room's history: stored, or placed and not yet stored.
pub async fn positions(c: &Client, room: &str, ids: &[Option<String>]) -> Result<HashMap<String, i64>> {
    let mut at = c.store.positions(room, ids.iter().flatten().cloned().collect()).await?;
    let wanted: HashSet<&str> = ids.iter().flatten().map(String::as_str).collect();
    c.with_room(room, |r| {
        for (id, seq) in r.pending().map(|e| (crate::sync::event_id_of(&e.raw), e.seq)).chain(r.events().iter().map(|e| (Some(e.event_id.clone()), e.rec.seq))) {
            if let Some(id) = id
                && wanted.contains(id.as_str())
            {
                at.insert(id, seq);
            }
        }
    });
    Ok(at)
}

/// What a page found counts for where the room sorts: a room whose newest events are reactions
/// sorted as if nothing had been said in it.
fn bump(r: &mut crate::client::RoomState, placed: &[Ev]) {
    for ev in placed {
        if crate::sync::bumps(ev) {
            r.rec.activity = r.rec.activity.max(ev.ts);
        }
    }
}

/// A page back from a room's chunk (by id), placed in its history and stored: the hole before
/// the chunk closes if the page reaches the run before it.
pub async fn fill(c: &Client, room: &str, chunk: i64, limit: u32, low: bool) -> Result<()> {
    let Some(token) = c.with_room(room, |r| r.rec.chunks.iter().find(|k| k.id == chunk).and_then(|k| k.back.clone())).flatten() else { return Ok(()) };
    let page = messages_with(c, room, Some(&token), "b", limit, low).await?;
    let ids: Vec<Option<String>> = page.events.iter().map(|e| crate::sync::event_id_of(&e.raw)).collect();
    let stored = positions(c, room, &ids).await?;
    absorb_members(c, room, &page.state);
    c.with_room_mut(room, |r| {
        let Some(i) = r.rec.chunks.iter().position(|k| k.id == chunk) else { return };
        // Another page from here went in meanwhile: this one is stale.
        if r.rec.chunks[i].back.as_deref() != Some(token.as_str()) {
            return;
        }
        let mut recs = chunks::apply_back(&mut r.rec, i, page.events, &ids, page.end.as_deref(), &stored);
        crate::timeline::send::claim(c, room, &mut recs);
        let placed = r.place(recs);
        bump(r, &placed);
        r.dirty = true;
    });
    c.persist(crate::store::Batch::default(), false).await
}

/// The latest page of a room with nothing stored: its history's first chunk.
pub async fn latest(c: &Client, room: &str, limit: u32, low: bool) -> Result<()> {
    let page = messages_with(c, room, None, "b", limit, low).await?;
    absorb_members(c, room, &page.state);
    c.with_room_mut(room, |r| {
        let mut recs = chunks::apply_latest(&mut r.rec, page.events, page.end.as_deref());
        crate::timeline::send::claim(c, room, &mut recs);
        if r.events.is_none() {
            r.events = Some(Vec::new());
            r.floor = i64::MIN;
        }
        let placed = r.place(recs);
        bump(r, &placed);
        r.dirty = true;
    });
    c.persist(crate::store::Batch::default(), false).await
}

/// One page back in a room's main timeline, shown at once. Answers whether it reached the
/// room's start.
pub async fn back(c: &Client, room: &str, limit: u32) -> Result<bool> {
    back_with(c, room, limit, true, false).await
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
    // Stored events not in memory first, so nothing is skipped.
    if load_older(c, room).await? {
        show(c, room, shown);
        return Ok(false);
    }
    let (empty, target) = c.with_room(room, |r| (r.rec.chunks.is_empty(), chunks::shown_to_fill(&r.rec).map(|i| r.rec.chunks[i].id))).unwrap_or((false, None));
    if empty {
        latest(c, room, limit, low).await?;
    } else if let Some(chunk) = target {
        fill(c, room, chunk, limit, low).await?;
    }
    show(c, room, shown);
    // At the start once the room's first event is in memory too (as `timeline::items` marks it):
    // filling the hole before a chunk can join it to stored history that isn't loaded yet.
    Ok(c.with_room(room, |r| chunks::at_start(&r.rec) && r.floor <= chunks::shown_from(&r.rec)).unwrap_or(true))
}

/// Loads the stored events of the shown history older than those in memory; answers whether
/// there were any.
pub async fn load_older(c: &Client, room: &str) -> Result<bool> {
    let Some(floor) = c.with_room(room, |r| (r.events.is_some() && r.floor > chunks::shown_from(&r.rec)).then_some(r.floor)).flatten() else { return Ok(false) };
    const PAGE: usize = 200;
    let recs = c.store.events_before(room, floor, PAGE as u32).await?;
    c.with_room_mut(room, |r| {
        if r.floor != floor {
            return; // loaded meanwhile
        }
        let all = recs.len() < PAGE;
        let mut older: Vec<Ev> = recs.into_iter().filter_map(Event::parse).map(Rc::new).collect();
        let from = if all { i64::MIN } else { older.first().map_or(i64::MIN, |e| e.rec.seq) };
        // Placed below what was in memory but not stored yet: not in what the store answered.
        let placed: Vec<EvRecord> = r.pending().filter(|e| e.seq >= from && e.seq < floor).cloned().collect();
        for rec in placed {
            let i = older.partition_point(|e| e.rec.seq < rec.seq);
            if let Some(ev) = Event::parse(rec.clone()) {
                match older.get(i) {
                    Some(e) if e.rec.seq == rec.seq => older[i] = Rc::new(ev),
                    _ => older.insert(i, Rc::new(ev)),
                }
            }
        }
        r.floor = from;
        if let Some(evs) = r.events.as_mut() {
            older.append(evs);
            *evs = older;
        }
    });
    Ok(true)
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
