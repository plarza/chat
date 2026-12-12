//! Older history: the newest hole in a room's timeline first, then before its oldest event.
//! Threads page through their replies, and windows around one event page both ways.

use std::collections::{BTreeSet, HashMap, HashSet};
use std::rc::Rc;

use serde_json::Value;

use crate::client::{Client, ViewKind};
use crate::error::Result;
use crate::model::{EvRecord, Event, Ev};
use crate::{api, crypto};
use crate::timeline::chunks;

struct Page {
    events: Vec<EvRecord>,
    end: Option<String>,
    state: Vec<Value>,
}

/// One `/messages` page from `from` (newest first going back), decrypted.
async fn messages(c: &Client, room: &str, from: Option<&str>, dir: &str, limit: u32, low: bool) -> Result<Page> {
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
        for e in r.pending().chain(r.events().iter()) {
            if wanted.contains(e.event_id.as_str()) {
                at.insert(e.event_id.clone(), e.rec.seq);
            }
        }
    });
    Ok(at)
}

/// Scroll and background search both fill the newest gap, or start at the end of a new room.
pub async fn page(c: &Client, room: &str, limit: u32, low: bool) -> Result<()> {
    let target = c.with_room(room, |r| {
        if r.rec.chunks.is_empty() {
            return Some((0, None));
        }
        let i = chunks::next_to_fill(&r.rec)?;
        Some((i, r.rec.chunks[i].back.clone()))
    }).flatten();
    let Some((i, token)) = target else { return Ok(()) };
    let page = messages(c, room, token.as_deref(), "b", limit, low).await?;
    let ids: Vec<_> = page.events.iter().map(|e| crate::sync::event_id_of(&e.raw)).collect();
    let stored = if token.is_some() { positions(c, room, &ids).await? } else { HashMap::new() };
    absorb_members(c, room, &page.state);
    let mut claimed = false;
    c.with_room_mut(room, |r| {
        // Chunks only append. A different token means a sync or another page got here first.
        if let Some(token) = token {
            if r.rec.chunks.get(i).and_then(|k| k.back.as_ref()) != Some(&token) {
                return;
            }
        } else if !r.rec.chunks.is_empty() {
            return;
        } else if r.events.is_none() {
            r.events = Some(Vec::new());
            r.floor = i64::MIN;
        }
        let mut recs = chunks::apply_back(&mut r.rec, i, page.events, &ids, page.end.as_deref(), &stored);
        claimed = crate::timeline::send::claim(c, room, &mut recs);
        for ev in r.place(recs) {
            if crate::sync::bumps(&ev) {
                r.rec.activity = r.rec.activity.max(ev.ts);
            }
        }
    });
    // A background page must not pin the full archive in every inactive room.
    // Also covers a foreground request finishing after its view has been closed.
    if !c.views.borrow().values().any(|v| v.room == room) {
        c.with_room_mut(room, |r| r.trim(crate::client::TAIL));
    }
    let mut batch = crate::store::Batch::default();
    if claimed { super::send::write_queue(c, &mut batch)?; }
    c.persist(batch, false).await
}

/// One page back in a room's main timeline, shown at once. Answers whether it reached the
/// room's start.
pub async fn back(c: &Client, room: &str, limit: u32) -> Result<bool> {
    back_with(c, room, limit, false).await
}

/// A page back for background work (a preview to find), shown, at low priority.
pub async fn back_low(c: &Client, room: &str, limit: u32) -> Result<bool> {
    back_with(c, room, limit, true).await
}

async fn back_with(c: &Client, room: &str, limit: u32, low: bool) -> Result<bool> {
    c.ensure_loaded(room).await?;
    // Stored events not in memory first, so nothing is skipped.
    if load_older(c, room).await? {
        c.refresh(&BTreeSet::from([room.to_owned()]));
        return Ok(false);
    }
    page(c, room, limit, low).await?;
    c.refresh(&BTreeSet::from([room.to_owned()]));
    // At the start once the room's first event is in memory too (as `timeline::items` marks it):
    // filling the hole before a chunk can join it to stored history that isn't loaded yet.
    Ok(c.with_room(room, |r| chunks::complete(&r.rec) && r.floor <= chunks::shown_from(&r.rec)).unwrap_or(true))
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
        for ev in r.pending().filter(|e| e.rec.seq >= from && e.rec.seq < floor) {
            match older.binary_search_by_key(&ev.rec.seq, |e| e.rec.seq) {
                Ok(i) => older[i] = ev.clone(),
                Err(i) => older.insert(i, ev.clone()),
            }
        }
        r.floor = from;
        if let Some(evs) = r.events.as_mut() {
            r.revision += 1;
            older.append(evs);
            *evs = older;
        }
    });
    Ok(true)
}

/// Merge a server page into a timeline that always reads oldest first.
fn extend(events: &mut Vec<Ev>, page: Vec<EvRecord>, forward: bool) {
    let mut seen: HashSet<String> = events.iter().map(|e| e.event_id.clone()).collect();
    let fresh = page.into_iter().filter_map(Event::parse)
        .filter(|e| seen.insert(e.event_id.clone())).map(Rc::new);
    if forward {
        events.extend(fresh);
    } else {
        let mut older: Vec<_> = fresh.collect();
        older.reverse();
        older.append(events);
        *events = older;
    }
}

/// A thread's replies, fetched (a page back from `from`).
pub async fn thread_back(c: &Client, room: &str, root: &str, limit: u32) -> Result<bool> {
    let from = match c.threads.borrow().get(root) {
        Some(t) if t.next.is_none() => return Ok(true),
        Some(t) => t.next.clone(),
        None => None,
    };
    let mut path = format!("/_matrix/client/v1/rooms/{}/relations/{}/m.thread?dir=b&limit={limit}", api::encode(room), api::encode(root));
    if let Some(f) = &from {
        path.push_str(&format!("&from={}", api::encode(f)));
    }
    let v = c.api.get(&path).await?;
    let mut evs = Vec::new();
    for e in v["chunk"].as_array().into_iter().flatten() {
        let mut rec = EvRecord { seq: 0, raw: e.to_string(), clear: None, shield: None, utd: None, txn: None, redacted_by: None };
        crypto::decrypt_record(c, room, &mut rec).await;
        evs.push(rec);
    }
    let next = v["next_batch"].as_str().map(str::to_owned).filter(|n| Some(n) != from.as_ref());
    let done = next.is_none();
    {
        let mut threads = c.threads.borrow_mut();
        if let Some(t) = threads.get(root) && (t.next.is_none() || t.next != from) {
            return Ok(t.next.is_none());
        }
        let t = threads.entry(root.to_owned()).or_default();
        extend(&mut t.events, evs, false);
        t.next = next;
    }
    c.refresh(&BTreeSet::from([room.to_owned()]));
    Ok(done)
}

#[derive(Default)]
pub struct ThreadPages {
    events: Vec<Ev>,
    next: Option<String>,
}

impl ThreadPages {
    /// Insert the fetched replies where they overlap the synced tail. Respect /relations
    /// order but keep synced copies (redactions, transaction IDs) and later live replies.
    pub fn merge(&self, root: &str, events: &mut Vec<Ev>) {
        let pos: HashMap<_, _> = self.events.iter().enumerate().map(|(i, e)| (e.event_id.as_str(), i)).collect();
        let start = events.iter().position(|e| pos.contains_key(e.event_id.as_str()))
            .or_else(|| events.iter().position(|e| e.thread_root() == Some(root))).unwrap_or(events.len());
        let mut replies = self.events.clone();
        events.retain(|e| {
            let Some(&i) = pos.get(e.event_id.as_str()) else { return true };
            replies[i] = e.clone();
            false
        });
        events.splice(start..start, replies);
    }
}

/// A window of room history centered on a search result.
pub struct Context {
    pub target: String,
    pub events: Vec<Ev>,
    pub start: Option<String>,
    pub end: Option<String>,
}

pub async fn context(c: &Client, room: &str, event: &str) -> Result<Context> {
    let path = format!("/_matrix/client/v3/rooms/{}/context/{}?limit=30&filter=%7B%22lazy_load_members%22%3Atrue%7D", api::encode(room), api::encode(event));
    let v = c.api.get(&path).await?;
    let mut raws: Vec<Value> = v["events_before"].as_array().cloned().unwrap_or_default();
    raws.reverse();
    raws.push(v["event"].clone());
    raws.extend(v["events_after"].as_array().cloned().unwrap_or_default());
    absorb_members(c, room, v["state"].as_array().map(Vec::as_slice).unwrap_or(&[]));
    let mut events = Vec::new();
    let mut seen = HashSet::new();
    for (k, e) in raws.iter().enumerate() {
        if !e["event_id"].as_str().is_some_and(|id| seen.insert(id)) {
            continue;
        }
        let mut rec = EvRecord { seq: k as i64, raw: e.to_string(), clear: None, shield: None, utd: None, txn: None, redacted_by: None };
        crypto::decrypt_record(c, room, &mut rec).await;
        if let Some(ev) = Event::parse(rec) {
            events.push(Rc::new(ev));
        }
    }
    // Fold in the same edits search knows, even if /context ends before them.
    let targets = events.iter().filter(|e| super::shown(e)).map(|e| e.event_id.clone()).collect();
    for edit in c.store.message_edits(room, targets).await? {
        if !seen.contains(edit.event_id.as_str()) {
            events.push(Rc::new(edit));
        }
    }
    Ok(Context {
        target: event.to_owned(),
        events,
        start: v["start"].as_str().map(str::to_owned),
        end: v["end"].as_str().map(str::to_owned),
    })
}

/// Pages a detached window back (`forward` false) or forward; answers whether it reached that end.
pub async fn detached(c: &Client, room: &str, key: &str, forward: bool, limit: u32) -> Result<bool> {
    let Some(subscription) = c.subscription(key) else { return Ok(true) };
    let mut visited = HashSet::new();
    loop {
        let from = {
            let views = c.views.borrow();
            let Some(ViewKind::Around(d)) = views.get(key).map(|v| &v.kind) else { return Ok(true) };
            let Some(from) = (if forward { &d.end } else { &d.start }) else { return Ok(true) };
            from.clone()
        };
        if !visited.insert(from.clone()) {
            return Err(crate::error::Error::invalid("History page repeated"));
        }
        let page = messages(c, room, Some(&from), if forward { "f" } else { "b" }, limit, false).await?;
        if c.subscription(key) != Some(subscription) {
            return Ok(true);
        }
        absorb_members(c, room, &page.state);
        let reached = page.end.is_none();
        let added = {
            // The other direction may have loaded while we waited.
            let mut views = c.views.borrow_mut();
            let Some(ViewKind::Around(d)) = views.get_mut(key).map(|v| &mut v.kind) else { return Ok(true) };
            let cursor = if forward { &mut d.end } else { &mut d.start };
            if cursor.as_ref() != Some(&from) {
                return Ok(cursor.is_none());
            }
            *cursor = page.end;
            let old = d.events.len();
            extend(&mut d.events, page.events, forward);
            let fresh = if forward { &d.events[old..] } else { &d.events[..d.events.len() - old] };
            fresh.iter().any(|e| super::shown(e) && e.thread_root().is_none() && !c.derived().ignored.contains(&e.sender))
        };
        c.refresh(&BTreeSet::from([room.to_owned()]));
        // A duplicate-only page doesn't move the scroll edge, so no new scroll fires.
        if added || reached {
            return Ok(reached);
        }
    }
}
