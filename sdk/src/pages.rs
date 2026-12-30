//! A chat from its first message to its last, as one thing: its pages (`store::pages`), and after
//! them its newest messages, live (`timeline`). Where one ends and the other begins is settled
//! when a chat is opened, and stays while it's open.
//!
//! Pages are read from the store by whoever draws them, on their own thread. What a page doesn't
//! say itself is kept here for them (`People`): who everyone is now, whose receipt is where, and
//! what you just did that the server hasn't confirmed.

use std::cell::RefCell;
use std::collections::{BTreeSet, HashMap};
use std::rc::{Rc, Weak};

use futures_channel::oneshot;

use crate::client::{Client, Inner, ViewKind};
use crate::error::Result;
use crate::history;
use crate::model::{EvRecord, Event, Names};
use crate::store::pages::{Over, People, Reader, page_of, start_of};
use crate::timeline::{self, chunks};

pub struct State {
    pub reader: Reader,
    wake: RefCell<Option<oneshot::Sender<()>>>,
    rooms: RefCell<HashMap<String, Room>>,
    /// Who's told of pages that changed, by chat.
    told: RefCell<HashMap<String, Vec<Weak<RefCell<BTreeSet<i64>>>>>>,
}

/// Every page of a chat, as one that changed: who people are, say.
pub const ALL: i64 = i64::MIN;

/// Of an open chat, what its pages were last given.
#[derive(Default)]
struct Room {
    names: Option<std::sync::Arc<Names>>,
    derived: u64,
    whole: bool,
    receipts: Vec<(i64, String, u64)>,
    /// Where the events are that receipts are at, those that are no longer in memory.
    at: HashMap<String, Option<i64>>,
    looking: bool,
    /// What you did that isn't confirmed.
    mine: (Vec<String>, BTreeSet<String>),
    over: std::sync::Arc<Over>,
}

impl State {
    pub fn new(reader: Reader) -> State {
        State { reader, wake: Default::default(), rooms: Default::default(), told: Default::default() }
    }

    /// Pages may be stale: they're made again soon.
    pub fn wake(&self) {
        if let Some(w) = self.wake.take() {
            let _ = w.send(());
        }
    }

    /// A chat has this many more events than are here: its pages for them are there at once, without rows.
    pub fn expect(&self, c: &Client, room: &str, count: u64) {
        let Some(lo) = c.with_room(room, |r| chunks::next_to_fill(&r.rec).map_or((1 << 32) | (1 << 31), |i| r.rec.chunks[i].lo)) else { return };
        self.reader.expect(room, lo - count as i64..lo);
        if self.rooms.borrow().contains_key(room) {
            announce(c, room, page_of(lo - count as i64)..=page_of(lo));
        }
    }

    pub fn tell(&self, room: &str) -> Rc<RefCell<BTreeSet<i64>>> {
        let set = Rc::new(RefCell::new(BTreeSet::new()));
        self.told.borrow_mut().entry(room.to_owned()).or_default().push(Rc::downgrade(&set));
        set
    }
}

fn announce(c: &Inner, room: &str, pages: impl IntoIterator<Item = i64>) {
    let mut told = c.pages.told.borrow_mut();
    let Some(all) = told.get_mut(room) else { return };
    all.retain(|w| w.strong_count() > 0);
    let pages: Vec<i64> = pages.into_iter().collect();
    for w in all.iter().filter_map(Weak::upgrade) {
        w.borrow_mut().extend(&pages);
    }
    if all.is_empty() {
        told.remove(room);
    }
    if !pages.is_empty() {
        c.feeds.wake(&format!("pages:{room}"));
    }
}

/// Between two times the last pages of chats are made.
const ENDS: u64 = 64 * 1024;

/// How many of the newest events are live: more than a screenful, so opening reads no page.
const LIVE: u32 = 128;

/// Where what's live can begin at the earliest: after the newest gap that sync left. Across it, the message before would stand right above
/// one from much later, as if nothing were missing; pages say what's still to come.
fn after_gap(rec: &crate::model::RoomRecord) -> i64 {
    chunks::next_to_fill(rec).map_or(i64::MIN, |i| start_of(page_of(rec.chunks[i].lo)))
}

/// Sync skipped ahead in a chat that may be open: its live end begins there now, and what was live before is in pages.
pub fn skipped(c: &Client, room: &str) {
    let Some(from) = c.with_room(room, |r| after_gap(&r.rec)) else { return };
    let mut open = false;
    for v in c.views.borrow_mut().values_mut().filter(|v| v.room == room && matches!(v.kind, ViewKind::Room) && v.from < from) {
        v.from = from;
        v.dirty = true;
        open = true;
    }
    if open {
        c.with_room_mut(room, |r| {
            if r.floor < from {
                r.floor = from;
                r.revision += 1;
                if let Some(events) = r.events.as_mut() {
                    events.retain(|e| e.rec.seq >= from);
                }
            }
        });
    }
}

/// Has a chat's live end in memory, from the start of a page. Answers where that is, or
/// `i64::MIN` when that's all there is.
pub async fn live_end(c: &Client, room: &str) -> Result<i64> {
    let (whole, first, gap) = c
        .with_room(room, |r| (chunks::complete(&r.rec), r.rec.chunks.last().map(|k| k.lo), after_gap(&r.rec)))
        .unwrap_or((false, None, i64::MIN));
    let newest = c.store.events_before(room, i64::MAX, LIVE).await?;
    let all = (newest.len() as u32) < LIVE;
    if all && whole {
        load(c, room, i64::MIN).await?;
        return Ok(i64::MIN);
    }
    // What comes before goes to pages, so an open chat whose history is on its way doesn't
    // gather it all here.
    let from = newest.first().map(|e| e.seq).or(first).unwrap_or((1 << 32) | (1 << 31));
    let from = start_of(page_of(from)).max(gap);
    load(c, room, from).await?;
    Ok(from)
}

/// Has every event from `from` on in memory, and none before.
async fn load(c: &Client, room: &str, from: i64) -> Result<()> {
    let floor = c.with_room(room, |r| r.floor).unwrap_or(i64::MAX);
    let older = if floor > from { c.store.history_range(room, from, floor, true, u32::MAX).await? } else { vec![] };
    c.with_room_mut(room, |r| {
        if r.floor != floor {
            return;
        }
        let mut older: Vec<_> = older.into_iter().filter_map(Event::parse).map(Rc::new).collect();
        for ev in r.pending().filter(|e| e.rec.seq >= from && e.rec.seq < floor) {
            match older.binary_search_by_key(&ev.rec.seq, |e| e.rec.seq) {
                Ok(i) => older[i] = ev.clone(),
                Err(i) => older.insert(i, ev.clone()),
            }
        }
        r.floor = from;
        r.revision += 1;
        if let Some(evs) = r.events.as_mut() {
            older.append(evs);
            older.retain(|e| e.rec.seq >= from);
            *evs = older;
        }
    });
    Ok(())
}

/// Keeps what pages are shown with as the chat has it now. Called when a chat that's open is
/// worked out again.
pub fn meet(c: &Client, room: &str) {
    let Some((names, whole, rec_receipts, floor)) = c.with_room(room, |r| {
        let here: std::collections::HashSet<&str> = r.events().iter().map(|e| e.event_id.as_str()).collect();
        let old: Vec<_> = r.rec.receipts.iter().filter(|(u, x)| **u != c.me && !here.contains(x.event_id.as_str())).map(|(u, x)| (u.clone(), x.event_id.clone(), x.ts)).collect();
        (r.rec.names(), chunks::complete(&r.rec), old, r.floor)
    }) else { return };
    if floor == i64::MIN && whole {
        return; // No pages.
    }
    let derived = c.derived();
    let mine: (Vec<String>, BTreeSet<String>) = {
        let q = c.sends.borrow();
        (q.pending_folds(room, &c.me).iter().map(|e| e.rec.raw.clone()).collect(), q.taken_back.iter().cloned().collect())
    };
    let mut rooms = c.pages.rooms.borrow_mut();
    let now = rooms.entry(room.to_owned()).or_default();
    let missing: Vec<String> = rec_receipts.iter().filter(|(_, id, _)| !now.at.contains_key(id)).map(|(_, id, _)| id.clone()).collect();
    if !missing.is_empty() && !now.looking {
        now.looking = true;
        let (c, room) = (c.clone(), room.to_owned());
        c.runtime.clone().spawn(async move {
            let found = c.store.positions(&room, missing.clone()).await.unwrap_or_default();
            if let Some(now) = c.pages.rooms.borrow_mut().get_mut(&room) {
                now.looking = false;
                now.at.extend(missing.into_iter().map(|id| { let at = found.get(&id).copied(); (id, at) }));
            }
            meet(&c, &room);
        });
    }
    let receipts: Vec<_> = rec_receipts.into_iter().filter_map(|(u, id, ts)| Some(((*now.at.get(&id)?)?, u, ts))).collect();
    let everyone = now.names.as_ref().is_none_or(|n| !std::sync::Arc::ptr_eq(n, &names)) || now.derived != derived.generation || now.whole != whole;
    if mine != now.mine {
        now.mine = mine.clone();
        let (c, room) = (c.clone(), room.to_owned());
        c.runtime.clone().spawn(async move { over(&c, &room, mine).await });
    }
    if !everyone && receipts == now.receipts {
        return;
    }
    let first = now.names.is_none();
    let mut changed: BTreeSet<i64> = receipts.iter().chain(&now.receipts).filter(|r| !(receipts.contains(r) && now.receipts.contains(r))).map(|r| page_of(r.0)).collect();
    if everyone && !first {
        changed = BTreeSet::from([ALL]);
    }
    (now.names, now.derived, now.whole, now.receipts) = (Some(names), derived.generation, whole, receipts);
    give(c, room, now, &derived.ignored);
    drop(rooms);
    announce(c, room, changed);
}

fn give(c: &Client, room: &str, now: &Room, ignored: &BTreeSet<String>) {
    let people = People { names: now.names.clone().unwrap_or_default(), ignored: ignored.clone(), receipts: now.receipts.clone(), whole: now.whole, over: now.over.clone() };
    c.pages.reader.meet(room, Some(people));
}

/// What you did to messages in pages (a reaction, an edit, a deletion) shows at once.
async fn over(c: &Client, room: &str, (folds, gone): (Vec<String>, BTreeSet<String>)) {
    let pending: Vec<EvRecord> = folds.into_iter().map(|raw| EvRecord { seq: 0, raw, clear: None, shield: None, utd: None, txn: None, redacted_by: None }).collect();
    let mut about: Vec<String> = pending.iter().filter_map(|r| Event::parse(r.clone())).flat_map(|e| timeline::about(&e)).map(|a| a.0).collect();
    // What's gone and is known to be, needs nothing more.
    let gone: Vec<Event> = c.store.events_by_id(gone.into_iter().collect()).await.unwrap_or_default().into_iter()
        .filter(|(r, _)| r == room).filter_map(|(_, e)| Event::parse(e)).filter(|e| !e.redacted).collect();
    for e in &gone {
        about.push(e.event_id.clone());
        about.extend(timeline::about(e).into_iter().map(|a| a.0));
    }
    let pages: BTreeSet<i64> = c.store.positions(room, about).await.unwrap_or_default().into_values().map(page_of).collect();
    let mut rooms = c.pages.rooms.borrow_mut();
    let Some(now) = rooms.get_mut(room) else { return };
    let changed: BTreeSet<i64> = pages.union(&now.over.pages).copied().collect();
    if changed.is_empty() {
        return;
    }
    now.over = std::sync::Arc::new(Over { pending, gone: gone.into_iter().map(|e| e.event_id).collect(), pages });
    give(c, room, now, &c.derived().ignored);
    drop(rooms);
    announce(c, room, changed);
}

/// The last who had a chat open has left it.
pub fn forget(c: &Client, room: &str) {
    c.pages.rooms.borrow_mut().remove(room);
    c.pages.reader.meet(room, None);
}

/// Makes stale pages again, those of an open chat first, for as long as there are any.
pub async fn run(c: Client) {
    // The last pages of a chat change with each message, so they're made now and then.
    let mut ends = 0;
    let mut ended = crate::rt::now_ms();
    let mut failed = 0u32;
    let mut left = history::pictures::Left::default();
    loop {
        let open = c.views.borrow().values().find(|v| matches!(v.kind, ViewKind::Room | ViewKind::Opening)).map(|v| v.room.clone());
        #[cfg(target_arch = "wasm32")]
        crate::rt::background().await;
        // Few at a time: a message being stored waits for these.
        match c.store.index(&c.me, open.clone(), if cfg!(target_arch = "wasm32") { 1 } else { 8 }, ends == 1).await {
            Ok(made) if !made.is_empty() => {
                let mut by: HashMap<String, Vec<i64>> = HashMap::new();
                for (room, at) in made {
                    by.entry(room).or_default().push(at);
                }
                for (room, pages) in by {
                    announce(&c, &room, pages);
                }
                crate::rt::sleep(0).await;
                continue;
            }
            Ok(_) => {}
            Err(e) => aza_rt::warn!("making pages failed", why = aza_rt::kind(&e)),
        }
        let mut wait = None;
        if history::pending(&c, None).is_none() {
            if ends == 0 {
                ends = 1;
                continue;
            }
            ends = 2;
            match history::pictures::some(&c, open, &mut left).await {
                Ok(true) => {
                    failed = 0;
                    continue;
                }
                Ok(false) => failed = 0,
                Err(e) => {
                    aza_rt::warn!("fetching small pictures failed", why = aza_rt::kind(&e), status = e.status());
                    failed += 1;
                    wait = Some(1000 << failed.min(10));
                }
            }
        }
        let connection = history::pictures::changed();
        let (tx, rx) = oneshot::channel();
        *c.pages.wake.borrow_mut() = Some(tx);
        match wait {
            Some(ms) => drop(futures_util::future::select(rx, Box::pin(crate::rt::sleep(ms))).await),
            None => {
                // The engine is gone; or there's something new, or another connection.
                if let futures_util::future::Either::Left((Err(_), _)) = futures_util::future::select(rx, connection).await {
                    return;
                }
                // What woke this may be the first of many.
                crate::rt::sleep(256).await;
            }
        }
        if ends == 2 && crate::rt::now_ms() - ended > ENDS {
            ends = 0;
            ended = crate::rt::now_ms();
        }
    }
}
