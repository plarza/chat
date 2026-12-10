//! Where each of a room's events goes in its history, and what's missing from it.
//!
//! A room's stored history is a list of chunks, oldest first. A chunk is a run of events the
//! server gave without a hole: a sync's timeline, then every page fetched back from its start.
//! Between two chunks there's a hole, until fetching back from the newer one reaches an event of
//! the older one: then the newer is `joined` to it, and the two read as one.
//!
//! - Every chunk numbers its events in a range of its own: `id << 32`, from the middle of it,
//!   down as older events come and up as newer ones do. No chunk runs into another, whatever it
//!   grows by, so an event's `seq` never changes.
//! - A chunk is only ever made at the newest end (a sync that skipped ahead), so ids rise with
//!   time, and ordering by `seq` is the timeline's order across every chunk.
//! - An event is stored once: the store says where every event it holds is, and one the server
//!   sends again stays where it is.
//! - What a room shows is its newest chunk and every older one joined to it: an older run shows
//!   once the hole before it is filled, never with a hole in between.
//!
//! The functions here only decide; their callers fetch, decrypt and store.

use std::collections::HashMap;

use serde::{Deserialize, Serialize};

use crate::model::{EvRecord, RoomRecord};

/// A run of a room's history with no hole in it.
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct Chunk {
    pub id: i64,
    /// Its oldest event's seq, and one past its newest's (equal while it has none).
    pub lo: i64,
    pub hi: i64,
    /// A `/messages` token for what's before its oldest event. `None` once there's nothing
    /// to fetch: it's `joined`, or it starts the room.
    pub back: Option<String>,
    /// Nothing is missing between it and the chunk before it.
    pub joined: bool,
}

impl Chunk {
    fn new(id: i64, back: Option<String>) -> Chunk {
        let mid = (id << 32) | (1 << 31);
        Chunk { id, lo: mid, hi: mid, back, joined: false }
    }
    pub fn contains(&self, seq: i64) -> bool {
        seq >> 32 == self.id
    }
}

/// The chunk a seq is in.
pub fn chunk_of(rec: &RoomRecord, seq: i64) -> Option<usize> {
    rec.chunks.iter().position(|k| k.contains(seq))
}

/// Where the shown history starts: the oldest seq of the newest chunk and those joined to it.
pub fn shown_from(rec: &RoomRecord) -> i64 {
    match shown_chunk(rec) {
        Some(i) => rec.chunks[i].lo,
        None => i64::MIN,
    }
}

/// The oldest chunk of those shown: the newest, and back through every one joined to it.
fn shown_chunk(rec: &RoomRecord) -> Option<usize> {
    let mut i = rec.chunks.len().checked_sub(1)?;
    while i > 0 && rec.chunks[i].joined {
        i -= 1;
    }
    Some(i)
}

/// The shown history goes back to the room's first event.
pub fn at_start(rec: &RoomRecord) -> bool {
    match shown_chunk(rec) {
        Some(i) => i == 0 && rec.chunks[0].back.is_none(),
        // Nothing stored: there may be history to fetch, from the end.
        None => false,
    }
}

/// Every event of the room is stored: no holes, and back to its first.
pub fn complete(rec: &RoomRecord) -> bool {
    rec.chunks.first().is_some_and(|k| k.back.is_none()) && rec.chunks.iter().skip(1).all(|k| k.joined)
}

/// The chunk to fetch back from next: the newest with something before it to fetch. A hole
/// nearest the present first, then before the oldest event.
pub fn next_to_fill(rec: &RoomRecord) -> Option<usize> {
    rec.chunks.iter().rposition(|k| !k.joined && k.back.is_some())
}

/// The chunk to fetch back from for the shown history: `None` when it's all there.
pub fn shown_to_fill(rec: &RoomRecord) -> Option<usize> {
    shown_chunk(rec).filter(|i| rec.chunks[*i].back.is_some())
}

fn new_chunk(rec: &mut RoomRecord, back: Option<String>) -> usize {
    let id = rec.chunks.last().map_or(1, |k| k.id + 1);
    rec.chunks.push(Chunk::new(id, back));
    rec.chunks.len() - 1
}

fn append(rec: &mut RoomRecord, i: usize, mut ev: EvRecord, out: &mut Vec<EvRecord>) {
    let k = &mut rec.chunks[i];
    ev.seq = k.hi;
    k.hi += 1;
    out.push(ev);
}

fn prepend(rec: &mut RoomRecord, i: usize, mut ev: EvRecord, out: &mut Vec<EvRecord>) {
    let k = &mut rec.chunks[i];
    k.lo -= 1;
    ev.seq = k.lo;
    out.push(ev);
}

/// A sync's timeline for a room, oldest first. `stored` says where each event already stored
/// is. Answers the events to store, each with its seq: those before what's stored, and those
/// after it (the room's news: their state is the room's now), each oldest first.
///
/// - Events after the last one stored continue the chunk that one is in.
/// - Events before the first one stored go before it, when it starts its chunk (a room opened
///   with a longer timeline sends what's stored again, with older events first).
/// - With nothing stored, a timeline the server cut short (`limited`) starts a new chunk, the
///   hole before it to fill from `prev_batch`; one it didn't continues the newest chunk.
pub fn apply_sync(rec: &mut RoomRecord, incoming: Vec<EvRecord>, ids: &[Option<String>], limited: bool, prev_batch: Option<&str>, stored: &HashMap<String, i64>) -> (Vec<EvRecord>, Vec<EvRecord>) {
    let at = |i: usize| ids[i].as_ref().and_then(|id| stored.get(id)).copied();
    let first = (0..incoming.len()).find(|&i| at(i).is_some());
    let last = (0..incoming.len()).rev().find(|&i| at(i).is_some());
    let mut out = Vec::new();
    if rec.chunks.is_empty() {
        new_chunk(rec, prev_batch.map(str::to_owned));
    }
    let (Some(first), Some(last)) = (first, last) else {
        // Nothing of it stored: on from the newest chunk, or after a hole.
        let newest = rec.chunks.len() - 1;
        let k = &rec.chunks[newest];
        let i = if limited && k.hi > k.lo { new_chunk(rec, prev_batch.map(str::to_owned)) } else { newest };
        if rec.chunks[i].hi == rec.chunks[i].lo && rec.chunks[i].back.is_none() {
            rec.chunks[i].back = prev_batch.map(str::to_owned);
        }
        for ev in incoming {
            append(rec, i, ev, &mut out);
        }
        return (Vec::new(), out);
    };
    let mut evs: Vec<Option<EvRecord>> = incoming.into_iter().map(Some).collect();
    // Older than what's stored: before it, if nothing is stored before it.
    let anchor = at(first).expect("stored");
    if let Some(i) = chunk_of(rec, anchor)
        && rec.chunks[i].lo == anchor
        && !rec.chunks[i].joined
        && first > 0
    {
        for ev in evs[..first].iter_mut().rev() {
            prepend(rec, i, ev.take().expect("once"), &mut out);
        }
        rec.chunks[i].back = prev_batch.map(str::to_owned);
        out.reverse();
    }
    let older = std::mem::take(&mut out);
    // Newer than what's stored: on from the last of it.
    let tail = at(last).expect("stored");
    if let Some(i) = chunk_of(rec, tail) {
        // Not at its chunk's end: the server has events after it that this has too, in
        // another order; what's new goes after them all.
        let i = if rec.chunks[i].hi == tail + 1 { i } else { rec.chunks.len() - 1 };
        for ev in evs[last + 1..].iter_mut() {
            append(rec, i, ev.take().expect("once"), &mut out);
        }
    }
    (older, out)
}

/// A page back from chunk `i` (`/messages`, newest first) and the token after it. Answers the
/// events to store. The page closes the hole before the chunk where it reaches an event an
/// older chunk has; events stored already are skipped.
pub fn apply_back(rec: &mut RoomRecord, i: usize, page: Vec<EvRecord>, ids: &[Option<String>], end: Option<&str>, stored: &HashMap<String, i64>) -> Vec<EvRecord> {
    let mut out = Vec::new();
    let mut closed = false;
    for (ev, id) in page.into_iter().zip(ids) {
        if let Some(seq) = id.as_ref().and_then(|id| stored.get(id)) {
            match chunk_of(rec, *seq) {
                Some(j) if j < i => {
                    // Reached the run before: everything between reads as one now.
                    for k in &mut rec.chunks[j + 1..=i] {
                        k.joined = true;
                        k.back = None;
                    }
                    closed = true;
                    break;
                }
                _ => continue,
            }
        }
        prepend(rec, i, ev, &mut out);
    }
    if !closed {
        let k = &mut rec.chunks[i];
        k.back = end.map(str::to_owned);
        // A hole with no way into it: nothing more can be fetched, so the runs read on.
        if k.back.is_none() && i > 0 {
            k.joined = true;
        }
    }
    out
}

/// A page from the end of a room that has nothing stored (`/messages` without a token, newest
/// first): its first chunk.
pub fn apply_latest(rec: &mut RoomRecord, page: Vec<EvRecord>, end: Option<&str>) -> Vec<EvRecord> {
    if !rec.chunks.is_empty() {
        return Vec::new();
    }
    let i = new_chunk(rec, None);
    let mut out = Vec::new();
    for ev in page.into_iter().rev() {
        append(rec, i, ev, &mut out);
    }
    rec.chunks[i].back = end.map(str::to_owned);
    out
}

/// An event this device sent that sync hasn't brought: after the newest.
pub fn apply_own(rec: &mut RoomRecord, ev: EvRecord) -> EvRecord {
    if rec.chunks.is_empty() {
        new_chunk(rec, None);
    }
    let i = rec.chunks.len() - 1;
    let mut out = Vec::new();
    append(rec, i, ev, &mut out);
    out.pop().expect("one")
}

#[cfg(test)]
mod tests {
    use super::*;

    fn ev(id: &str) -> EvRecord {
        EvRecord { seq: 0, raw: format!(r#"{{"event_id":"{id}","type":"m.room.message","sender":"@a:x","origin_server_ts":0,"content":{{}}}}"#), clear: None, shield: None, utd: None, txn: None, redacted_by: None }
    }

    /// A room's store, as the functions see it.
    #[derive(Default)]
    struct Room {
        rec: RoomRecord,
        stored: HashMap<String, i64>,
    }

    impl Room {
        fn keep(&mut self, out: Vec<EvRecord>) {
            for e in out {
                let id = crate::sync::event_id_of(&e.raw).unwrap();
                assert!(self.stored.insert(id, e.seq).is_none(), "stored twice");
            }
        }
        fn sync(&mut self, ids: &[&str], limited: bool, prev: Option<&str>) {
            let evs: Vec<EvRecord> = ids.iter().map(|i| ev(i)).collect();
            let ids: Vec<Option<String>> = ids.iter().map(|i| Some((*i).to_owned())).collect();
            let (older, newer) = apply_sync(&mut self.rec, evs, &ids, limited, prev, &self.stored);
            self.keep(older);
            self.keep(newer);
        }
        /// A page back from the chunk to fill next, newest first.
        fn back(&mut self, i: usize, ids: &[&str], end: Option<&str>) {
            let evs: Vec<EvRecord> = ids.iter().map(|i| ev(i)).collect();
            let ids: Vec<Option<String>> = ids.iter().map(|i| Some((*i).to_owned())).collect();
            let out = apply_back(&mut self.rec, i, evs, &ids, end, &self.stored);
            self.keep(out);
        }
        /// Every stored event, in the timeline's order.
        fn order(&self) -> Vec<&str> {
            let mut v: Vec<(&i64, &String)> = self.stored.iter().map(|(k, s)| (s, k)).collect();
            v.sort();
            v.into_iter().map(|(_, k)| k.as_str()).collect()
        }
        fn shown(&self) -> Vec<&str> {
            let from = shown_from(&self.rec);
            let mut v: Vec<(&i64, &String)> = self.stored.iter().filter(|(_, s)| **s >= from).map(|(k, s)| (s, k)).collect();
            v.sort();
            v.into_iter().map(|(_, k)| k.as_str()).collect()
        }
    }

    #[test]
    fn a_sync_then_pages_back_to_the_start() {
        let mut r = Room::default();
        r.sync(&["e4", "e5"], true, Some("t3"));
        assert!(!at_start(&r.rec));
        assert_eq!(next_to_fill(&r.rec), Some(0));
        r.back(0, &["e3", "e2"], Some("t1"));
        r.back(0, &["e1"], None);
        assert_eq!(r.order(), ["e1", "e2", "e3", "e4", "e5"]);
        assert!(at_start(&r.rec) && complete(&r.rec));
        assert_eq!(next_to_fill(&r.rec), None);
    }

    #[test]
    fn a_sync_that_skips_ahead_leaves_a_hole_that_shows_only_once_filled() {
        let mut r = Room::default();
        r.sync(&["a1", "a2"], true, Some("ta"));
        r.sync(&["a3"], false, None);
        r.sync(&["b1", "b2"], true, Some("tb"));
        assert_eq!(r.rec.chunks.len(), 2);
        // Only the newest run shows: the old one is on the far side of a hole.
        assert_eq!(r.shown(), ["b1", "b2"]);
        // The hole is filled before anything older.
        assert_eq!(next_to_fill(&r.rec), Some(1));
        r.back(1, &["x2", "x1"], Some("tx"));
        assert_eq!(r.shown(), ["x1", "x2", "b1", "b2"]);
        // The page reaches a3: the hole closes there, and what's after it isn't stored twice.
        r.back(1, &["x0", "a3", "a2"], Some("ty"));
        assert_eq!(r.order(), ["a1", "a2", "a3", "x0", "x1", "x2", "b1", "b2"]);
        assert_eq!(r.shown(), r.order());
        assert_eq!(next_to_fill(&r.rec), Some(0));
        assert!(!complete(&r.rec));
    }

    #[test]
    fn a_hole_closes_on_any_event_of_the_older_run_not_only_its_newest() {
        let mut r = Room::default();
        r.sync(&["a1", "a2", "a3"], true, Some("ta"));
        r.sync(&["b1"], true, Some("tb"));
        // A page that starts below the old run's newest event (it was redacted, say).
        r.back(1, &["x1", "a2", "a1"], Some("t"));
        assert_eq!(r.order(), ["a1", "a2", "a3", "x1", "b1"]);
        assert!(r.rec.chunks[1].joined);
    }

    #[test]
    fn a_longer_timeline_for_an_opened_room_goes_before_whats_stored() {
        let mut r = Room::default();
        r.sync(&["e4", "e5"], true, Some("t3"));
        // Subscribed with a bigger timeline: what's stored again, older events first.
        r.sync(&["e1", "e2", "e3", "e4", "e5", "e6"], true, Some("t0"));
        assert_eq!(r.order(), ["e1", "e2", "e3", "e4", "e5", "e6"]);
        assert_eq!(r.rec.chunks.len(), 1);
        assert_eq!(r.rec.chunks[0].back.as_deref(), Some("t0"));
    }

    #[test]
    fn events_sent_again_stay_where_they_are() {
        let mut r = Room::default();
        r.sync(&["e1", "e2"], true, Some("t0"));
        r.sync(&["e2", "e3"], false, None);
        r.sync(&["e3", "e4"], true, Some("t"));
        assert_eq!(r.order(), ["e1", "e2", "e3", "e4"]);
        assert_eq!(r.rec.chunks.len(), 1);
    }

    #[test]
    fn a_hole_with_no_way_into_it_reads_on() {
        let mut r = Room::default();
        r.sync(&["a1"], true, None);
        r.sync(&["b1"], true, Some("tb"));
        r.back(1, &["x1"], None);
        assert!(r.rec.chunks[1].joined);
        assert_eq!(r.shown(), ["a1", "x1", "b1"]);
    }

    #[test]
    fn many_holes_fill_newest_first_and_order_holds() {
        let mut r = Room::default();
        for n in 0..5 {
            r.sync(&[&format!("s{n}a"), &format!("s{n}b")], true, Some(&format!("t{n}")));
        }
        assert_eq!(r.rec.chunks.len(), 5);
        while let Some(i) = next_to_fill(&r.rec) {
            if i == 0 {
                r.back(0, &[], None);
                continue;
            }
            // Each hole has one event, then the run before.
            let before = r.rec.chunks[i - 1].id;
            let prev_last = r.order().into_iter().filter(|id| r.stored[*id] >> 32 == before).last().unwrap().to_owned();
            let fill = format!("h{i}");
            r.back(i, &[&fill, &prev_last], Some("x"));
        }
        assert!(complete(&r.rec));
        assert_eq!(r.order(), ["s0a", "s0b", "h1", "s1a", "s1b", "h2", "s2a", "s2b", "h3", "s3a", "s3b", "h4", "s4a", "s4b"]);
        assert_eq!(r.shown(), r.order());
    }

    #[test]
    fn a_chunk_grows_without_reaching_the_next() {
        let mut r = Room::default();
        r.sync(&["a"], true, Some("t"));
        r.sync(&["b"], true, Some("t"));
        // Far more than any page brings, back from the newer chunk: still above the older.
        let page: Vec<String> = (0..5000).map(|n| format!("p{n}")).collect();
        let refs: Vec<&str> = page.iter().map(String::as_str).collect();
        r.back(1, &refs, Some("t"));
        let a = r.stored["a"];
        assert!(r.stored.values().filter(|s| **s >> 32 == 2).all(|s| *s > a));
    }
}
