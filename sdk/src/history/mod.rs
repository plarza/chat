//! One demand-driven queue feeds preview repair, search and archive reads.
//! The durable progress indicator is each room's chunk table. Room changes
//! update the queue by ID, and the executor sleeps when no work is eligible.
mod bulk;
pub mod pictures;

use crate::client::{Client, Inner, RoomState};
use crate::error::{Error, Result};
use crate::model::Membership;
use crate::{crypto, rt};
use crate::timeline::{self, chunks, paginate};
use futures_channel::oneshot;
use std::cmp::Reverse;
use std::collections::{BTreeMap, BTreeSet, HashMap, HashSet};
use std::rc::Rc;

/// What an older app left first, then chats with nothing to show in the list, then the newest.
type Rank = (u8, Reverse<u64>);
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
    /// Everything is on its way in one stream: a page asked for meanwhile would only move the
    /// place the stream's next part goes on from.
    streaming: bool,
    /// Pages being asked for, each of which moves that place too: a stream begins after them.
    paging: usize,
    /// The chat last opened.
    open: Option<String>,
    /// Rooms whose events are still in the store of the app before this one.
    old: HashSet<String>,
    /// One page of them at a time.
    importing: Rc<async_lock::Mutex<()>>,
}

fn needed(room: &RoomState, old: &HashSet<String>) -> bool {
    old.contains(&room.rec.id) || room.rec.membership == Membership::Joined
        && !room.rec.is_space()
        && !chunks::complete(&room.rec)
}

/// What an older app left and isn't here yet, before anything reads the store.
pub async fn load(c: &Client) -> Result<()> {
    let old = c.store.importing().await?;
    if old.is_empty() {
        c.store.import_done().await?;
    }
    c.history.borrow_mut().old = old.into_iter().collect();
    Ok(())
}

/// Waits until a room's own history is all here. Its record says which events are stored, so it
/// can't be shown or added to before.
pub async fn imported(c: &Client, room: &str) -> Result<()> {
    while import(c, room).await? {
        rt::sleep(0).await;
    }
    Ok(())
}

/// Brings over a page of a room's events. Answers whether there may be more.
async fn import(c: &Client, room: &str) -> Result<bool> {
    let turn = {
        let h = c.history.borrow();
        if !h.old.contains(room) {
            return Ok(false);
        }
        h.importing.clone()
    };
    let _turn = turn.lock().await;
    if !c.history.borrow().old.contains(room) {
        return Ok(false);
    }
    if c.store.import_page(room).await? {
        return Ok(true);
    }
    let last = {
        let mut h = c.history.borrow_mut();
        h.old.remove(room);
        h.old.is_empty()
    };
    if last {
        c.store.import_done().await?;
        // Keys that came meanwhile may be for messages that weren't here to be read with them.
        crypto::retry_all(c).await;
    }
    Ok(false)
}

impl State {
    fn update(&mut self, c: &Client, id: &str) {
        if let Some(rank) = self.ranks.remove(id) {
            self.ready.remove(&(rank, id.to_owned()));
        }
        let rooms = c.rooms.borrow();
        let Some(room) = rooms.get(id).filter(|r| needed(r, &self.old)) else {
            self.retry.remove(id);
            return;
        };
        if self.retry.contains_key(id) {
            return;
        }
        let old = self.old.contains(id);
        let preview = !old && !self.repair.contains(id)
            && room.events.is_some()
            && !room
                .events()
                .iter()
                .any(|e| timeline::shown(e) && !e.is_state() && e.thread_root().is_none());
        let rank = (if old { 0 } else if preview { 1 } else { 2 }, Reverse(room.rec.activity));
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
        if let Some(id) = self.open.as_ref().filter(|id| self.ranks.contains_key(*id)) {
            return Some((id.clone(), false));
        }
        self.ready
            .first()
            .map(|((kind, _), id)| (id.clone(), *kind == 1))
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
        .find(|r| needed(r, &h.old) && included(&r.rec.id))
        .map(|r| r.rec.id.clone())
}

/// A chat was opened: its history comes before the others'.
pub fn prefer(c: &Client, room: &str) {
    let mut h = c.history.borrow_mut();
    h.open = Some(room.to_owned());
    h.signal();
}

/// More of everyone's history is stored: a search that waits for some looks again.
fn came(c: &Client) {
    for tx in std::mem::take(&mut c.history.borrow_mut().waiting).into_values().flatten() {
        let _ = tx.send(Ok(()));
    }
}

/// A page is being asked for, until this is dropped.
pub struct Paging(Client);

impl Paging {
    pub fn new(c: &Client) -> Paging {
        c.history.borrow_mut().paging += 1;
        Paging(c.clone())
    }
}

impl Drop for Paging {
    fn drop(&mut self) {
        self.0.history.borrow_mut().paging -= 1;
    }
}

/// While everything is on its way in one stream: waits for the next of it. Answers whether it was.
pub async fn streamed(c: &Client, room: &str) -> bool {
    let streaming = c.history.borrow().streaming;
    streaming && more(c, room.to_owned()).await.is_ok()
}

/// Resolves once more of a chat's history is here: the next part of the stream, or a page of its own.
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
    if c.history.borrow().old.contains(id) {
        return import(c, id).await.map(drop);
    }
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

/// Between two tries of a stream the server wouldn't begin: it has as many as it can take, or is
/// starting. Meanwhile history comes page by page.
const AGAIN_MS: u64 = 64_000;

/// Everything there is of every chat, in one go. Answers when to ask again for what it left.
async fn stream(c: &Client) -> u64 {
    loop {
        let rooms: Vec<String> = {
            let h = c.history.borrow();
            let old: HashSet<&String> = h.old.iter().collect();
            let first = h.open.iter().filter(|id| h.ranks.contains_key(*id)).cloned();
            first.chain(h.ready.iter().map(|(_, id)| id.clone())).filter(|id| !old.contains(id)).collect()
        };
        if rooms.is_empty() {
            return 0;
        }
        let mut got = 0;
        c.history.borrow_mut().streaming = true;
        while c.history.borrow().paging > 0 && !c.stopped.get() {
            rt::sleep(16).await;
        }
        let read = bulk::read(c, rooms.clone(), &mut got).await;
        {
            let mut h = c.history.borrow_mut();
            h.streaming = false;
            for id in &rooms {
                h.update(c, id);
            }
        }
        came(c);
        match read {
            Ok(true) => return 0,
            Ok(false) => return u64::MAX,
            Err(_) if c.stopped.get() => return u64::MAX,
            // Cut on the way: it goes on from the last part that came whole.
            Err(e) if got > 0 => {
                aza_rt::warn!("the stream of history was cut", why = aza_rt::kind(&e));
                rt::sleep(250).await;
            }
            Err(e) => {
                aza_rt::warn!("no stream of history now", why = aza_rt::kind(&e));
                return rt::now_ms() + AGAIN_MS;
            }
        }
    }
}

async fn run(c: Client) {
    while !c.history.borrow().initialized {
        idle(&c, None).await;
    }
    if c.history.borrow().waiting.is_empty() {
        idle(&c, Some(1500)).await;
    }
    // Everything, in one go. What it leaves (another server's history, a chat that moved on
    // meanwhile), and all of it where the server can't, comes page by page.
    crate::crypto::recovery::download_all(&c).await.unwrap_or_else(|e| aza_rt::warn!("reading the key backup failed", why = aza_rt::kind(&e)));
    let mut again_at = stream(&c).await;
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
            c.feeds.set("history", r#"{"reading":false}"#.into());
            idle(&c, delay).await;
            c.feeds.set("history", r#"{"reading":true}"#.into());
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
        // A page past where the stream had to end (events only other servers have): what's below
        // comes in one go again.
        let again = rt::now_ms() >= again_at && result.is_ok() && !preview && c.with_room(&id, |r| needed(r, &c.history.borrow().old)).unwrap_or(false);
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
                aza_rt::warn!("a page of history failed", why = aza_rt::kind(e), status = e.status());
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
        if again {
            again_at = stream(&c).await;
        }
        if pages > 0 && pages.is_multiple_of(20) && c.history.borrow().waiting.is_empty() {
            if let Err(e) = c.store.compact().await {
                aza_rt::warn!("compressing the store failed", why = aza_rt::kind(&e));
            }
        }
    }
}

/// The store's compression, to the end of what there is to do (a page of rows a step), yielding
/// between steps: run between pages of history, and once it's all in.
async fn compact(c: &Client) {
    loop {
        let step = match c.store.compact().await {
            Ok(false) => c.store.mend().await,
            other => other,
        };
        match step {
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
            Err(e) => return aza_rt::warn!("compressing the store failed", why = aza_rt::kind(&e)),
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
        aza_rt::warn!("reading the key backup failed", why = aza_rt::kind(&e), status = e.status());
    }
}
