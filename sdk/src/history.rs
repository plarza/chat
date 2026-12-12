//! Every chat's whole history, read into the store in the background: search finds anything
//! ever said, in any chat, without asking the server.
//!
//! - One page at a time, at low priority: a chat being searched first, then the most recently
//!   active chat with more to read. Its holes first (a sync that skipped ahead leaves one), then
//!   back from its oldest stored event to its first.
//! - Pages go where the user's own scrolling back puts them (`paginate::page`): into the room's
//!   history, in memory only where memory already reaches.
//! - Where it is lives in each room's record (its chunks, `timeline::chunks`), written with each
//!   page, so it carries on where it stopped, after a reload or the app's next launch.
//! - Keys for what it can't read come from the key backup as it goes, and what waited for them
//!   is decrypted where it's stored.

use std::collections::{BTreeMap, BTreeSet};

use crate::client::Client;
use crate::error::{Error, Result};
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
    /// Chats whose last page failed, and when they're tried again.
    failed: BTreeMap<String, u64>,
    started: bool,
    /// Megolm sessions already asked of the backup, in this run.
    asked: BTreeSet<String>,
    /// The whole backup was read once this run: after that, only sessions it lacked are asked.
    all: bool,
    /// The final page is still in progress until decryption finishes.
    active: Option<String>,
    /// A search waiting for a particular room gives it priority over background work.
    waiting: BTreeMap<String, Vec<futures_channel::oneshot::Sender<Result<()>>>>,
    wake: Option<futures_channel::oneshot::Sender<()>>,
}

fn unread(r: &crate::client::RoomState) -> bool {
    r.rec.membership == Membership::Joined && !r.rec.is_space() && !chunks::complete(&r.rec)
}

/// An unfinished room can still insert matches *above* the last visible hit.
pub fn pending(c: &Client, scope: Option<&[String]>) -> Option<String> {
    let included = |id: &String| scope.is_none_or(|ids| ids.contains(id));
    if let Some(room) = c.history.borrow().active.as_ref().filter(|id| included(id)) {
        return Some(room.clone());
    }
    c.rooms.borrow().values().filter(|r| unread(r) && included(&r.rec.id))
        .max_by_key(|r| r.rec.activity).map(|r| r.rec.id.clone())
}

/// Wait for another page in the search scope. A failed request isn't the end of history.
pub async fn more(c: &Client, room: String) -> Result<()> {
    if c.stopped.get() {
        return Err(Error::Cancelled);
    }
    let rx = {
        let mut h = c.history.borrow_mut();
        // A user retry takes priority over the background reader's backoff.
        h.failed.remove(&room);
        let (tx, rx) = futures_channel::oneshot::channel();
        h.waiting.entry(room).or_default().push(tx);
        if let Some(wake) = h.wake.take() {
            let _ = wake.send(());
        }
        rx
    };
    rx.await.map_err(|_| Error::Cancelled)?
}

pub fn stop(c: &crate::client::Inner) {
    let mut h = c.history.borrow_mut();
    h.waiting.clear();
    h.wake.take();
}

fn next(c: &Client) -> Option<String> {
    let mut h = c.history.borrow_mut();
    let now = rt::now_ms();
    h.failed.retain(|_, until| *until > now);
    if let Some(id) = h.waiting.keys().next() {
        return Some(id.clone());
    }
    c.rooms.borrow().values().filter(|r| unread(r) && !h.failed.contains_key(&r.rec.id))
        .max_by_key(|r| r.rec.activity).map(|r| r.rec.id.clone())
}

/// Recheck the queue when sync adds work, including the first completed list.
/// No periodic scans of every chat, missing key and compression table while idle.
pub fn notify(c: &Client, changed: &BTreeSet<String>) {
    if !c.list_loaded.get() || c.history.borrow().wake.is_none() { return }
    if c.history.borrow().started && !changed.iter().any(|id| c.with_room(id, unread).unwrap_or(false)) { return }
    if let Some(wake) = c.history.borrow_mut().wake.take() { let _ = wake.send(()); }
}

async fn wait(c: &Client) {
    let (tx, rx) = futures_channel::oneshot::channel();
    let retry = {
        let mut h = c.history.borrow_mut();
        h.wake = Some(tx);
        h.failed.values().copied().min()
    };
    if let Some(at) = retry {
        let _ = futures_util::future::select(rx, Box::pin(rt::sleep(at.saturating_sub(rt::now_ms())))).await;
    } else {
        let _ = rx.await;
    }
    c.history.borrow_mut().wake = None;
}

/// Starts reading, once the first sync has brought the list in.
pub fn start(c: &Client) {
    let c = c.clone();
    rt::spawn(async move {
        while !c.list_loaded.get() || c.sync.borrow().pos.is_none() {
            if c.stopped.get() {
                return;
            }
            wait(&c).await;
        }
        c.history.borrow_mut().started = true;
        // A moment for what the UI asks first.
        rt::sleep(2_000).await;
        let mut pages = 0u32;
        while !c.stopped.get() {
            let Some(room) = next(&c) else {
                keys(&c).await;
                compact(&c).await;
                // Maintenance yielded. Check again before installing the waiter.
                if c.stopped.get() || next(&c).is_some() { continue }
                reading(&c, false);
                wait(&c).await;
                if c.stopped.get() { return }
                reading(&c, true);
                continue;
            };
            c.history.borrow_mut().active = Some(room.clone());
            let result = page(&c, &room).await;
            let maintain = match &result {
                Ok(done) => {
                    pages += 1;
                    *done || pages % KEYS_EVERY == 0
                }
                Err(e) => {
                    rt::warn(&format!("[history] {room}: {e}"));
                    c.history.borrow_mut().failed.insert(room.clone(), rt::now_ms() + RETRY_MS);
                    false
                }
            };
            if maintain {
                keys(&c).await;
            }
            c.history.borrow_mut().active = None;
            if let Some(waiters) = c.history.borrow_mut().waiting.remove(&room) {
                for tx in waiters {
                    let _ = tx.send(result.as_ref().map(|_| ()).map_err(|e| Error::Network(e.to_string())));
                }
            }
            if maintain {
                compact(&c).await;
            }
        }
    });
}

/// A paused reader may still have failed rooms waiting for a retry.
fn reading(c: &Client, now: bool) {
    c.emit("history", "snapshot", &serde_json::json!({ "reading": now }).to_string());
}

/// Reads one page of a room's history into the store; answers whether it has all of it now.
/// The hole nearest the present first, then back from its oldest event (`timeline::chunks`).
pub async fn page(c: &Client, room: &str) -> Result<bool> {
    paginate::page(c, room, PAGE, true).await?;
    if c.views.borrow().values().any(|v| v.room == room) {
        c.refresh(&BTreeSet::from([room.to_owned()]));
    }
    Ok(c.with_room(room, |r| chunks::complete(&r.rec)).unwrap_or(true))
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
