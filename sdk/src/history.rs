//! Every chat's whole history, read into the store in the background: search finds anything
//! ever said, in any chat, without asking the server.
//!
//! - One page at a time, at low priority: a chat being searched first, then the most recently
//!   active chat with more to read. Its holes first (a sync that skipped ahead leaves one), then
//!   back from its oldest stored event to its first.
//! - Pages go to the store only, not to memory: an open timeline loads them as it scrolls.
//! - Where it is lives in each room's record (its holes and its token back), written with each
//!   page, so it carries on where it stopped, after a reload or the app's next launch.
//! - Keys for what it can't read come from the key backup as it goes, and what waited for them
//!   is decrypted where it's stored.

use std::cell::RefCell;
use std::collections::{BTreeMap, BTreeSet, HashSet};
use std::rc::Rc;

use crate::client::Client;
use crate::error::Result;
use crate::model::{Event, Gap, Membership};
use crate::timeline::paginate;
use crate::{rt, sync};

/// Events per page: as many as servers give at once.
const PAGE: u32 = 500;
/// A chat whose page failed is left this long before it's tried again.
const RETRY_MS: u64 = 5 * 60_000;
/// Pages read between asking the key backup for what they couldn't decrypt.
const KEYS_EVERY: u32 = 20;

#[derive(Default)]
pub struct State {
    /// Chats to read before any other, most recent ask first.
    front: Vec<String>,
    /// Chats whose last page failed, and when they're tried again.
    failed: BTreeMap<String, u64>,
    /// Megolm sessions already asked of the backup, in this run.
    asked: BTreeSet<String>,
    /// The whole backup was read once this run: after that, only sessions it lacked are asked.
    all: bool,
    /// Whether the reader is waiting for something to do.
    idle: bool,
    /// Who waits for the reader's next page: of a chat, or of any (`None`). Each hears whether
    /// it may have brought more in.
    waiting: Vec<(Option<String>, futures_channel::oneshot::Sender<bool>)>,
}

thread_local! {
    /// Wakes the reader when it's idle: a chat to read came up.
    static WAKE: RefCell<Option<futures_channel::oneshot::Sender<()>>> = const { RefCell::new(None) };
}

fn wake() {
    if let Some(tx) = WAKE.with(|w| w.borrow_mut().take()) {
        let _ = tx.send(());
    }
}

/// Reads this chat's history before any other's.
pub fn first(c: &Client, room: &str) {
    let mut h = c.history.borrow_mut();
    h.front.retain(|r| r != room);
    h.front.push(room.to_owned());
    h.failed.remove(room);
    if h.idle {
        drop(h);
        wake();
    }
}

/// Waits for the next page of `room`'s history (any chat's, without one), read before any other
/// chat's. False when there's none to read: all of it is in, or reading it failed.
pub async fn more(c: &Client, room: Option<&str>) -> bool {
    let now = rt::now_ms();
    let left = {
        let rooms = c.rooms.borrow();
        let failed = c.history.borrow().failed.clone();
        let readable = |r: &crate::client::RoomState| r.rec.membership == Membership::Joined && !r.rec.is_space() && unread(r) && failed.get(&r.rec.id).is_none_or(|t| *t <= now);
        match room {
            Some(id) => rooms.get(id).is_some_and(readable),
            None => rooms.values().any(readable),
        }
    };
    if !left || c.stopped.get() {
        return false;
    }
    let (tx, rx) = futures_channel::oneshot::channel();
    c.history.borrow_mut().waiting.push((room.map(str::to_owned), tx));
    match room {
        Some(id) => first(c, id),
        None => {
            if c.history.borrow().idle {
                wake();
            }
        }
    }
    rx.await.unwrap_or(false)
}

/// Tells who waits on `room` (and on any chat) whether its page may have brought more in; with
/// no room, there's nothing left to read.
fn read(c: &Client, room: Option<&str>, ok: bool) {
    let waiting = std::mem::take(&mut c.history.borrow_mut().waiting);
    let (now, later): (Vec<_>, Vec<_>) = waiting.into_iter().partition(|(w, _)| room.is_none() || w.is_none() || w.as_deref() == room);
    c.history.borrow_mut().waiting = later;
    for (w, tx) in now {
        let _ = tx.send(room.is_some() && (ok || w.is_none()));
    }
}

/// Whether a room has history left to read.
fn unread(r: &crate::client::RoomState) -> bool {
    !(r.rec.reached_start && r.rec.gaps.is_empty())
}

fn next(c: &Client) -> Option<String> {
    let now = rt::now_ms();
    let rooms = c.rooms.borrow();
    let mut h = c.history.borrow_mut();
    let failed = h.failed.clone();
    let readable = |r: &crate::client::RoomState| r.rec.membership == Membership::Joined && !r.rec.is_space() && unread(r) && failed.get(&r.rec.id).is_none_or(|t| *t <= now);
    while let Some(id) = h.front.last().cloned() {
        if rooms.get(&id).is_some_and(|r| readable(r)) {
            return Some(id);
        }
        h.front.pop();
    }
    rooms.values().filter(|r| readable(r)).max_by_key(|r| r.rec.activity).map(|r| r.rec.id.clone())
}

/// Starts reading, once the first sync has brought the list in.
pub fn start(c: &Client) {
    let c = c.clone();
    rt::spawn(async move {
        while !c.list_loaded.get() || c.sync.borrow().pos.is_none() {
            if c.stopped.get() {
                return;
            }
            rt::sleep(500).await;
        }
        // A moment for what the UI asks first.
        rt::sleep(2_000).await;
        let mut pages = 0u32;
        while !c.stopped.get() {
            let Some(room) = next(&c) else {
                read(&c, None, false);
                keys(&c).await;
                compact(&c).await;
                // Nothing left: a sync that skips ahead, a new chat or an invite accepted makes
                // more, and anything that failed is due again in a while.
                let (tx, rx) = futures_channel::oneshot::channel();
                WAKE.with(|w| *w.borrow_mut() = Some(tx));
                c.history.borrow_mut().idle = true;
                let _ = futures_util::future::select(rx, Box::pin(rt::sleep(30_000))).await;
                c.history.borrow_mut().idle = false;
                continue;
            };
            let result = page(&c, &room).await;
            read(&c, Some(&room), result.is_ok());
            match result {
                Ok(done) => {
                    pages += 1;
                    if done || pages % KEYS_EVERY == 0 {
                        keys(&c).await;
                        compact(&c).await;
                    }
                }
                Err(e) => {
                    rt::warn(&format!("[history] {room}: {e}"));
                    c.history.borrow_mut().failed.insert(room, rt::now_ms() + RETRY_MS);
                }
            }
        }
    });
}

/// Reads one page of a room's history into the store; answers whether it has all of it now.
pub async fn page(c: &Client, room: &str) -> Result<bool> {
    let Some((gap, prev, reached, first_seq)) = c.with_room(room, |r| (r.rec.gaps.iter().max_by_key(|g| g.before_seq).cloned(), r.rec.prev_batch.clone(), r.rec.reached_start, r.rec.first_seq)) else {
        return Ok(true);
    };
    let (from, below, gap) = match gap {
        Some(g) => (g.token.clone(), g.before_seq, Some(g)),
        None if reached => return Ok(true),
        None => (prev, first_seq, None),
    };
    let Some(from) = from else {
        // A hole with no way back into it, or no token at all: nothing more to read there.
        c.with_room_mut(room, |r| {
            match &gap {
                Some(g) => r.rec.gaps.retain(|x| x != g),
                None => r.rec.reached_start = true,
            }
            r.dirty = true;
        });
        c.persist(crate::store::Batch::default(), false).await?;
        return Ok(c.with_room(room, |r| !unread(r)).unwrap_or(true));
    };
    let page = paginate::messages_with(c, room, Some(&from), "b", PAGE, true).await?;
    let ids: Vec<String> = page.events.iter().filter_map(|e| sync::event_id_of(&e.raw)).collect();
    let known = c.store.known(ids).await?;
    // A hole closes where the page reaches the run before it.
    let older: HashSet<String> = match &gap {
        Some(g) => c.store.events_before(room, g.before_seq, 50).await?.iter().filter_map(|e| sync::event_id_of(&e.raw)).collect(),
        None => HashSet::new(),
    };
    let mut closed = page.end.is_none();
    let mut fresh = Vec::new();
    let mut seq = below;
    for mut rec in page.events {
        let id = sync::event_id_of(&rec.raw).unwrap_or_default();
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
    let shown = c.views.borrow().values().any(|v| v.room == room);
    c.with_room_mut(room, |r| {
        for e in &page.state {
            if e["type"] == "m.room.member"
                && let Some(k) = e["state_key"].as_str()
                && !r.rec.state.get("m.room.member").is_some_and(|m| m.contains_key(k))
            {
                r.rec.set_state("m.room.member", k, e.to_string());
            }
        }
        // A hole the loaded events span: what fills it goes in among them too.
        let spans = gap.as_ref().is_some_and(|g| r.events.as_ref().is_some_and(|evs| evs.first().is_some_and(|f| f.rec.seq < g.before_seq)));
        for rec in &fresh {
            let Some(ev) = Event::parse(rec.clone()) else { continue };
            if sync::bumps(&ev) {
                r.rec.activity = r.rec.activity.max(ev.ts);
            }
            if spans && let Some(evs) = r.events.as_mut() {
                paginate::insert_sorted(evs, Rc::new(ev));
            }
        }
        match &gap {
            Some(g) => {
                r.rec.gaps.retain(|x| x != g);
                if !closed {
                    r.rec.gaps.push(Gap { before_seq: seq, token: page.end.clone() });
                }
            }
            None => {
                r.rec.first_seq = seq;
                r.rec.prev_batch = page.end.clone();
                r.rec.reached_start = page.end.is_none();
            }
        }
        r.unsaved.extend(fresh);
        r.dirty = true;
    });
    c.persist(crate::store::Batch::default(), false).await?;
    if shown {
        c.refresh(&BTreeSet::from([room.to_owned()]));
    }
    Ok(c.with_room(room, |r| !unread(r)).unwrap_or(true))
}

/// The store's compression, to the end of what there is to do (a page of rows a step), yielding
/// between steps: run between pages of history, and once it's all in.
async fn compact(c: &Client) {
    loop {
        match c.store.compact().await {
            Ok(true) if !c.stopped.get() => rt::sleep(0).await,
            Ok(_) => return,
            Err(e) => return rt::warn(&format!("[history] compressing the store: {e}")),
        }
    }
}

/// Asks the key backup for the sessions stored events wait for (each once a run): many at
/// once is the whole backup in one request.
async fn keys(c: &Client) {
    let Ok(missing) = c.store.missing_sessions().await else { return };
    let (wanted, all) = {
        let mut h = c.history.borrow_mut();
        let wanted: Vec<(String, String)> = missing.into_iter().filter(|(_, s)| h.asked.insert(s.clone())).collect();
        let all = wanted.len() > 25 && !h.all;
        if all {
            h.all = true;
        }
        (wanted, all)
    };
    if wanted.is_empty() {
        return;
    }
    let out = if all { crate::crypto::recovery::download_all(c).await } else { crate::crypto::recovery::download_sessions(c, &wanted).await };
    if let Err(e) = out {
        rt::warn(&format!("[history] the key backup: {e}"));
    }
}
