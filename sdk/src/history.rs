//! Every chat's whole history, read into the store in the background: search finds anything
//! ever said, in any chat, without asking the server.
//!
//! - One page at a time, at low priority: a chat being searched first, then the most recently
//!   active chat with more to read. Its holes first (a sync that skipped ahead leaves one), then
//!   back from its oldest stored event to its first.
//! - Pages go where the user's own scrolling back puts them (`paginate::fill`): into the room's
//!   history, in memory only where memory already reaches.
//! - Where it is lives in each room's record (its chunks, `timeline::chunks`), written with each
//!   page, so it carries on where it stopped, after a reload or the app's next launch.
//! - Keys for what it can't read come from the key backup as it goes, and what waited for them
//!   is decrypted where it's stored.

use std::cell::RefCell;
use std::collections::{BTreeMap, BTreeSet};

use crate::client::Client;
use crate::error::Result;
use crate::model::Membership;
use crate::timeline::{chunks, paginate};
use crate::rt;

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
    !chunks::complete(&r.rec)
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
                reading(&c, false);
                let _ = futures_util::future::select(rx, Box::pin(rt::sleep(30_000))).await;
                reading(&c, true);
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

/// Whether the reader is at work, as the "history" topic shows. Not reading is every chat's
/// history in, the keys its events wait for asked of the backup, and the store compressed.
fn reading(c: &Client, now: bool) {
    c.history.borrow_mut().idle = !now;
    c.emit("history", "snapshot", &serde_json::json!({ "reading": now }).to_string());
}

/// Reads one page of a room's history into the store; answers whether it has all of it now.
/// The hole nearest the present first, then back from its oldest event (`timeline::chunks`).
pub async fn page(c: &Client, room: &str) -> Result<bool> {
    let Some((empty, target)) = c.with_room(room, |r| (r.rec.chunks.is_empty(), chunks::next_to_fill(&r.rec).map(|i| r.rec.chunks[i].id))) else {
        return Ok(true);
    };
    if empty {
        paginate::latest(c, room, PAGE, true).await?;
    } else if let Some(chunk) = target {
        paginate::fill(c, room, chunk, PAGE, true).await?;
    }
    if c.views.borrow().values().any(|v| v.room == room) {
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
