//! Chunks are stored oldest first. A sync that skips ahead starts a new chunk. Its backward
//! token marks the gap before it until a page overlaps older history or runs out of pages.
//! Without a token we read straight through to the preceding chunk.
//!
//! Each chunk owns a range of sequence numbers centred at `(id << 32) + (1 << 31)`, growing
//! down for history and up for live events. Existing events keep their positions.

use std::collections::{HashMap, HashSet};

use serde::{Deserialize, Serialize};

use crate::model::{EvRecord, RoomRecord};

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct Chunk {
    pub id: i64,
    /// The occupied range, oldest first. Equal bounds mean an empty chunk.
    pub lo: i64,
    pub hi: i64,
    pub back: Option<String>,
}

/// The newest gap is both the first one to fill and the start of what can be shown.
pub fn next_to_fill(rec: &RoomRecord) -> Option<usize> {
    rec.chunks.iter().rposition(|k| k.back.is_some())
}

pub fn shown_from(rec: &RoomRecord) -> i64 {
    rec.chunks.get(next_to_fill(rec).unwrap_or(0)).map_or(i64::MIN, |k| k.lo)
}

/// An empty list still needs its first page.
pub fn complete(rec: &RoomRecord) -> bool {
    !rec.chunks.is_empty() && next_to_fill(rec).is_none()
}

fn chunk_of(rec: &RoomRecord, seq: i64) -> Option<usize> {
    rec.chunks.iter().position(|k| k.id == seq >> 32)
}

fn new_chunk(rec: &mut RoomRecord, back: Option<&str>) -> usize {
    let id = rec.chunks.last().map_or(1, |k| k.id + 1);
    let mid = (id << 32) | (1 << 31);
    rec.chunks.push(Chunk { id, lo: mid, hi: mid, back: back.map(str::to_owned) });
    rec.chunks.len() - 1
}

/// Keep the first occurrence in wire order, including for a backwards page. A repeat within
/// the page hasn't reached the store yet, so checking stored positions alone would miss it.
fn unique<'a>(page: Vec<EvRecord>, ids: &'a [Option<String>], stored: &'a HashMap<String, i64>) -> impl Iterator<Item = (EvRecord, Option<i64>)> + 'a {
    let mut seen = HashSet::with_capacity(page.len());
    page.into_iter().zip(ids).filter_map(move |(ev, id)| {
        let id = id.as_deref()?;
        seen.insert(id).then(|| (ev, stored.get(id).copied()))
    })
}

/// A sync is oldest first. Return earlier history separately from new events, since only the
/// latter can update current room state.
pub fn apply_sync(rec: &mut RoomRecord, incoming: Vec<EvRecord>, ids: &[Option<String>], limited: bool, prev_batch: Option<&str>, stored: &HashMap<String, i64>) -> (Vec<EvRecord>, Vec<EvRecord>) {
    let mut older = Vec::new();
    let mut fresh = Vec::new();
    let mut last = None;
    for (ev, position) in unique(incoming, ids, stored) {
        let Some(anchor) = position else {
            fresh.push(ev);
            continue;
        };
        let Some(i) = chunk_of(rec, anchor) else { continue };
        let k = &mut rec.chunks[i];
        // New events before a stored chunk belong to its history. An earlier anchor
        // means this sync itself bridges the gap, even if there was no backward token.
        if anchor == k.lo {
            if let Some((j, _)) = last {
                if j < i {
                    k.back = None;
                }
            } else if !fresh.is_empty() && let Some(token) = prev_batch {
                k.back = Some(token.to_owned());
            }
            k.lo -= fresh.len() as i64;
            for (n, mut ev) in fresh.drain(..).enumerate() {
                ev.seq = k.lo + n as i64;
                older.push(ev);
            }
        }
        fresh.clear();
        last = Some((i, anchor));
    }
    let chunk = match last {
        Some((i, tail)) if rec.chunks[i].hi == tail + 1 => i,
        // If the server reordered known events, append the new ones after them all.
        Some(_) => rec.chunks.len() - 1,
        None => match rec.chunks.last_mut() {
            Some(k) if k.lo == k.hi => {
                if k.back.is_none() {
                    k.back = prev_batch.map(str::to_owned);
                }
                rec.chunks.len() - 1
            }
            Some(_) if !limited => rec.chunks.len() - 1,
            _ => new_chunk(rec, prev_batch),
        },
    };
    let k = &mut rec.chunks[chunk];
    let newer = fresh.into_iter().map(|mut ev| {
        ev.seq = k.hi;
        k.hi += 1;
        ev
    }).collect();
    (older, newer)
}

/// A page back, newest first. An overlap with an older chunk closes the intervening gaps.
pub fn apply_back(rec: &mut RoomRecord, i: usize, page: Vec<EvRecord>, ids: &[Option<String>], end: Option<&str>, stored: &HashMap<String, i64>) -> Vec<EvRecord> {
    if rec.chunks.is_empty() {
        new_chunk(rec, None);
    }
    let mut out = Vec::new();
    for (mut ev, position) in unique(page, ids, stored) {
        if let Some(seq) = position {
            if let Some(j) = chunk_of(rec, seq) && j < i {
                for k in &mut rec.chunks[j + 1..=i] {
                    k.back = None;
                }
                return out;
            }
            continue;
        }
        rec.chunks[i].lo -= 1;
        ev.seq = rec.chunks[i].lo;
        out.push(ev);
    }
    rec.chunks[i].back = end.map(str::to_owned);
    out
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
        assert!(!complete(&r.rec));
        assert_eq!(next_to_fill(&r.rec), Some(0));
        r.back(0, &["e3", "e2"], Some("t1"));
        r.back(0, &["e1"], None);
        assert_eq!(r.order(), ["e1", "e2", "e3", "e4", "e5"]);
        assert!(complete(&r.rec));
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
        assert!(r.rec.chunks[1].back.is_none());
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
    fn a_longer_sync_fills_the_gaps_it_spans() {
        let mut r = Room::default();
        r.sync(&["a"], true, Some("earlier"));
        r.sync(&["d"], true, Some("gap"));
        r.sync(&["g"], true, None);
        r.sync(&["a", "b", "c", "d", "e", "f", "g", "h"], true, Some("earlier"));
        assert_eq!(r.shown(), ["a", "b", "c", "d", "e", "f", "g", "h"]);
        assert_eq!(next_to_fill(&r.rec), Some(0));
        r.back(0, &["first"], None);
        assert_eq!(r.shown(), ["first", "a", "b", "c", "d", "e", "f", "g", "h"]);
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
        assert!(r.rec.chunks[1].back.is_none());
        assert_eq!(r.shown(), ["a1", "x1", "b1"]);
    }

    #[test]
    fn a_limited_sync_without_a_token_does_not_block_older_history() {
        let mut r = Room::default();
        r.sync(&["a"], true, Some("older"));
        r.sync(&["b"], true, None);
        assert_eq!(r.shown(), ["a", "b"]);
        assert_eq!(next_to_fill(&r.rec), Some(0));
        r.back(0, &["first"], None);
        assert_eq!(r.shown(), ["first", "a", "b"]);
        assert_eq!(next_to_fill(&r.rec), None);
        assert!(complete(&r.rec));
    }

    #[test]
    fn an_already_stored_tokenless_gap_cannot_stall_the_reader() {
        // The room store writes named MessagePack fields. Keep the old records and positions.
        let bytes = rmp_serde::to_vec_named(&serde_json::json!([
            {"id":1, "lo":6442450944_i64, "hi":6442450945_i64, "back":null, "joined":false},
            {"id":2, "lo":10737418240_i64, "hi":10737418241_i64, "back":null, "joined":false}
        ])).unwrap();
        let rec = RoomRecord { chunks: rmp_serde::from_slice(&bytes).unwrap(), ..Default::default() };
        assert_eq!(next_to_fill(&rec), None);
        assert!(complete(&rec));
        assert_eq!(shown_from(&rec), 6442450944);
    }

    #[test]
    fn repeated_ids_in_a_sync_get_one_position_each_in_server_order() {
        let mut r = Room::default();
        r.sync(&["c", "d", "c"], true, Some("older"));
        r.sync(&["a", "b", "a", "c", "d", "e", "d", "e"], true, None);
        assert_eq!(r.order(), ["a", "b", "c", "d", "e"]);
    }

    #[test]
    fn repeated_ids_in_a_back_page_get_one_position_each_in_server_order() {
        let mut r = Room::default();
        r.sync(&["d"], true, Some("older"));
        r.back(0, &["d", "c", "b", "c", "a"], None);
        assert_eq!(r.order(), ["a", "b", "c", "d"]);
    }

    #[test]
    fn repeated_ids_in_the_latest_page_get_one_position_each_in_server_order() {
        let mut r = Room::default();
        r.back(0, &["c", "b", "c", "a"], None);
        assert_eq!(r.order(), ["a", "b", "c"]);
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
