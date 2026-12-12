//! One demand-driven queue feeds preview repair, search and archive reads.
//! The durable progress indicator is each room's chunk table. Room changes
//! update the queue by ID, and the executor sleeps when no work is eligible.
use crate::client::{Client, Inner, RoomState};
use crate::error::{Error, Result};
use crate::model::Membership;
use crate::rt;
use crate::timeline::{self, chunks, paginate};
use futures_channel::oneshot;
use std::cmp::Reverse;
use std::collections::{BTreeMap, BTreeSet, HashMap, HashSet};

type Rank = (bool, Reverse<u64>);
type Reply = oneshot::Sender<Result<()>>;

#[derive(Default)]
pub struct State {
    initialized: bool,
    #[cfg(target_arch = "wasm32")]
    defer_until: u64,
    ready: BTreeSet<(Rank, String)>,
    ranks: HashMap<String, Rank>,
    repair: HashSet<String>,
    retry: BTreeMap<String, u64>,
    active: Option<String>,
    waiting: BTreeMap<String, Vec<Reply>>,
    wake: Option<oneshot::Sender<()>>,
    asked: BTreeSet<String>,
    all: bool,
}

fn needed(room: &RoomState) -> bool {
    room.rec.membership == Membership::Joined
        && !room.rec.is_space()
        && !chunks::complete(&room.rec)
}

impl State {
    fn update(&mut self, c: &Client, id: &str) {
        if let Some(rank) = self.ranks.remove(id) {
            self.ready.remove(&(rank, id.to_owned()));
        }
        let rooms = c.rooms.borrow();
        let Some(room) = rooms.get(id).filter(|r| needed(r)) else {
            self.retry.remove(id);
            return;
        };
        if self.retry.contains_key(id) {
            return;
        }
        let preview = !self.repair.contains(id)
            && room.events.is_some()
            && !room
                .events()
                .iter()
                .any(|e| timeline::shown(e) && !e.is_state() && e.thread_root().is_none());
        let rank = (!preview, Reverse(room.rec.activity));
        self.ready.insert((rank, id.to_owned()));
        self.ranks.insert(id.to_owned(), rank);
    }

    fn signal(&mut self) {
        if let Some(w) = self.wake.take() {
            let _ = w.send(());
        }
    }

    fn select(&mut self, c: &Client) -> Option<(String, bool)> {
        if let Some(room) = self.waiting.keys().next() {
            return Some((room.clone(), false));
        }
        let now = rt::now_ms();
        let due: Vec<_> = self
            .retry
            .iter()
            .filter(|(_, at)| **at <= now)
            .map(|(id, _)| id.clone())
            .collect();
        for id in due {
            self.retry.remove(&id);
            self.update(c, &id);
        }
        self.ready
            .first()
            .map(|((regular, _), id)| (id.clone(), !*regular))
    }
}

/// On a browser SQLite shares the worker with input. Give an active room
/// change a quiet period without starting another background write. Explicit
/// history and search requests always bypass it.
#[cfg(target_arch = "wasm32")]
const NAVIGATION_GRACE_MS: u64 = 200;

#[cfg(target_arch = "wasm32")]
pub fn navigating(c: &Client) {
    c.history.borrow_mut().defer_until = rt::now_ms() + NAVIGATION_GRACE_MS;
}

pub fn notify(c: &Client, changed: &BTreeSet<String>) {
    if !c.list_loaded.get() {
        return;
    }
    let mut h = c.history.borrow_mut();
    if !h.initialized {
        h.initialized = true;
        for id in c.rooms.borrow().keys() {
            h.update(c, id);
        }
        h.signal();
    } else {
        for id in changed {
            h.update(c, id);
        }
        if !h.ready.is_empty() {
            h.signal();
        }
    }
}

/// Until a page has finished decrypting, it can change the order of hits.
pub fn pending(c: &Client, scope: Option<&[String]>) -> Option<String> {
    let included = |id: &String| scope.is_none_or(|ids| ids.contains(id));
    let h = c.history.borrow();
    if let Some(id) = h.active.as_ref().filter(|id| included(id)) {
        return Some(id.clone());
    }
    if h.initialized {
        if let Some((_, id)) = h.ready.iter().find(|(_, id)| included(id)) {
            return Some(id.clone());
        }
        return h.retry.keys().find(|id| included(id)).cloned();
    }
    c.rooms
        .borrow()
        .values()
        .find(|r| needed(r) && included(&r.rec.id))
        .map(|r| r.rec.id.clone())
}

pub async fn more(c: &Client, room: String) -> Result<()> {
    if c.stopped.get() {
        return Err(Error::Cancelled);
    }
    let (tx, rx) = oneshot::channel();
    {
        let mut h = c.history.borrow_mut();
        h.retry.remove(&room);
        h.waiting.entry(room).or_default().push(tx);
        h.signal();
    }
    rx.await.map_err(|_| Error::Cancelled)?
}

pub fn stop(c: &Inner) {
    let mut h = c.history.borrow_mut();
    h.waiting.clear();
    h.signal();
}

async fn idle(c: &Client, delay: Option<u64>) {
    let (tx, rx) = oneshot::channel();
    c.history.borrow_mut().wake = Some(tx);
    if let Some(ms) = delay {
        let _ = futures_util::future::select(rx, Box::pin(rt::sleep(ms))).await;
    } else {
        let _ = rx.await;
    }
    c.history.borrow_mut().wake.take();
}

async fn read(c: &Client, id: &str, preview: bool) -> Result<()> {
    if preview {
        c.history.borrow_mut().repair.insert(id.to_owned());
        paginate::back_low(c, id, 30).await?;
    } else {
        // A smaller batch limits the time that synchronous OPFS work occupies
        // a wasm worker. Native has a dedicated database thread.
        let count = if cfg!(target_arch = "wasm32") {
            96
        } else {
            500
        };
        paginate::page(c, id, count, true).await?;
        if c.views.borrow().values().any(|v| v.room == id) {
            c.refresh(&BTreeSet::from([id.to_owned()]));
        }
    }
    Ok(())
}

pub fn start(c: &Client) {
    if c.sync.borrow().pos.is_some() && c.list_loaded.get() {
        notify(c, &BTreeSet::new());
    }
    c.runtime.clone().spawn(run(c.clone()));
}

async fn run(c: Client) {
    while !c.history.borrow().initialized {
        idle(&c, None).await;
    }
    if c.history.borrow().waiting.is_empty() {
        idle(&c, Some(1500)).await;
    }
    let mut pages = 0usize;
    loop {
        #[cfg(target_arch = "wasm32")]
        {
            let delay = {
                let h = c.history.borrow();
                if h.waiting.is_empty() {
                    h.defer_until
                        .saturating_sub(rt::now_ms())
                        .min(NAVIGATION_GRACE_MS)
                } else {
                    0
                }
            };
            if delay > 0 {
                idle(&c, Some(delay)).await;
                continue;
            }
        }
        let work = c.history.borrow_mut().select(&c);
        let Some((id, preview)) = work else {
            keys(&c).await;
            compact(&c).await;
            // Maintenance awaits the store, so check for intervening work.
            if c.history.borrow_mut().select(&c).is_some() {
                continue;
            }
            #[cfg(target_arch = "wasm32")]
            if c.history.borrow().defer_until > rt::now_ms() {
                continue;
            }
            let delay = c
                .history
                .borrow()
                .retry
                .values()
                .min()
                .map(|at| at.saturating_sub(rt::now_ms()));
            c.emit("history", "snapshot", r#"{"reading":false}"#);
            idle(&c, delay).await;
            c.emit("history", "snapshot", r#"{"reading":true}"#);
            continue;
        };
        #[cfg(target_arch = "wasm32")]
        if c.history.borrow().waiting.is_empty() {
            rt::background().await;
            if !c.history.borrow().waiting.is_empty()
                || c.history.borrow().defer_until > rt::now_ms()
            {
                continue;
            }
        }
        c.history.borrow_mut().active = Some(id.clone());
        let result = read(&c, &id, preview).await;
        if result.is_ok() {
            pages += 1;
            if pages.is_multiple_of(20)
                || c.with_room(&id, |r| r.rec.is_encrypted() && chunks::complete(&r.rec))
                    .unwrap_or(false)
            {
                keys(&c).await;
            }
        }
        {
            let mut h = c.history.borrow_mut();
            h.active = None;
            if let Err(e) = &result {
                rt::warn(&format!("[history] {id}: {e}"));
                h.retry.insert(id.clone(), rt::now_ms() + 300_000);
            }
            h.update(&c, &id);
            for tx in h.waiting.remove(&id).unwrap_or_default() {
                let _ = tx.send(
                    result
                        .as_ref()
                        .map(|_| ())
                        .map_err(|e| Error::Network(e.to_string())),
                );
            }
        }
        if pages > 0 && pages.is_multiple_of(20) && c.history.borrow().waiting.is_empty() {
            if let Err(e) = c.store.compact().await {
                rt::warn(&format!("[history] {e}"))
            }
        }
    }
}

/// The store's compression, to the end of what there is to do (a page of rows a step), yielding
/// between steps: run between pages of history, and once it's all in.
async fn compact(c: &Client) {
    loop {
        match c.store.compact().await {
            Ok(true) if !c.stopped.get() && c.history.borrow().waiting.is_empty() => {
                #[cfg(target_arch = "wasm32")]
                {
                    rt::background().await;
                    if c.history.borrow().defer_until > rt::now_ms() {
                        break;
                    }
                }
                #[cfg(not(target_arch = "wasm32"))]
                rt::sleep(0).await;
            }
            Ok(_) => return,
            Err(e) => return rt::warn(&format!("[history] compressing the store: {e}")),
        }
    }
}

/// Asks the key backup for the sessions stored events wait for (each once a run): many at
/// once is the whole backup in one request.
async fn keys(c: &Client) {
    let Ok(missing) = c.store.missing_sessions().await else {
        return;
    };
    let (wanted, all) = {
        let mut h = c.history.borrow_mut();
        let wanted: Vec<(String, String)> = missing
            .into_iter()
            .filter(|(_, s)| h.asked.insert(s.clone()))
            .collect();
        let all = wanted.len() > 25 && !h.all;
        if all {
            h.all = true;
        }
        (wanted, all)
    };
    if wanted.is_empty() {
        return;
    }
    let out = if all {
        crate::crypto::recovery::download_all(c).await
    } else {
        crate::crypto::recovery::download_sessions(c, &wanted).await
    };
    if let Err(e) = out {
        rt::warn(&format!("[history] the key backup: {e}"));
    }
}
