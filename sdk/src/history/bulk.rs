//! Every chat's whole history at once, where the server can (`network.aza.history` in our vmhs):
//! one answer, compressed, that has each chat's newest first, then the rest of each. How much
//! there is comes before any of it, so a chat has its full length at once.
//!
//! What's kept is marked as `/messages` pages are: each part carries the token it was read from
//! and the one that goes on. So it's resumed where it stopped, whatever stopped it, and either
//! way of reading history can go on where the other left off.

use std::collections::BTreeSet;

use serde::Deserialize;
use serde_json::{json, value::RawValue};

use crate::client::Client;
use crate::error::{Error, Result};
use crate::model::EvRecord;
use crate::timeline::{chunks, paginate, send};

const PATH: &str = "/_matrix/client/unstable/network.aza.history";
/// Events stored in one transaction: few at first, so the newest of every chat are there at once,
/// then twice as many each time up to the most. The index of event ids has no order, so a
/// transaction writes most of it whatever its size: large ones write a third as much in all.
const FIRST: usize = if cfg!(target_arch = "wasm32") { 256 } else { 1024 };
const MOST: usize = if cfg!(target_arch = "wasm32") { 256 } else { 16384 };

#[derive(Deserialize)]
struct Line<'a> {
    room: usize,
    count: Option<u64>,
    from: Option<String>,
    next: Option<String>,
    #[serde(borrow, default)]
    events: Vec<&'a RawValue>,
    #[serde(default)]
    members: Vec<serde_json::Value>,
}

/// Where a chat's history goes on: its newest gap, or from the start of a chat never read.
fn token(c: &Client, room: &str) -> Option<Option<String>> {
    c.with_room(room, |r| match chunks::next_to_fill(&r.rec) {
        Some(i) => Some(r.rec.chunks[i].back.clone()),
        None => r.rec.chunks.is_empty().then_some(None),
    })
    .flatten()
}

/// Reads in what these chats don't have, in this order, counting the events that came. Answers
/// false where the server can't.
///
/// A chat the server couldn't look at just now (`failed`), may not show (`refused`), or has only
/// the newest part of (`elsewhere`: `next` is where other servers' begins) isn't whole after
/// this. What's left of it is asked for with `/messages`, and then with this again.
pub async fn read(c: &Client, rooms: Vec<String>, got: &mut usize) -> Result<bool> {
    let asked: Vec<(String, Option<String>)> = rooms.into_iter().filter_map(|r| Some((r.clone(), token(c, &r)?))).collect();
    if asked.is_empty() {
        return Ok(true);
    }
    let body = json!({ "rooms": asked.iter().map(|(id, from)| match from {
        Some(f) => json!({ "id": id, "from": f }),
        None => json!({ "id": id }),
    }).collect::<Vec<_>>() });
    let Some(mut answer) = c.api.stream(PATH, body.to_string().as_bytes()).await? else { return Ok(false) };
    let mut unpack = Unpacker::new()?;
    // Where each chat is by what's been kept: a part that doesn't go on from there isn't.
    let mut at: Vec<Option<Option<String>>> = asked.iter().map(|(_, from)| Some(from.clone())).collect();
    let (mut kept, mut together) = (0, FIRST);
    let mut touched = BTreeSet::new();
    while let Some(bytes) = answer.next().await.map_err(Error::Network)? {
        for line in unpack.lines(&bytes)? {
            let line: Line = serde_json::from_slice(&line)?;
            let Some((room, _)) = asked.get(line.room) else { continue };
            let Some(from) = line.from else {
                if let Some(count) = line.count {
                    c.pages.expect(c, room, count);
                }
                continue;
            };
            let place = &mut at[line.room];
            // A chat that was never read has no token: its first part starts at its newest.
            if place.as_ref().is_none_or(|p| p.as_ref().is_some_and(|p| *p != from)) {
                *place = None;
                continue;
            }
            kept += line.events.len();
            *got += line.events.len();
            let all = keep(c, room, place.take().flatten(), line.next.clone(), &line.events, line.members).await;
            *place = all.then(|| line.next.clone());
            touched.insert(room.clone());
            if kept >= together {
                together = (together * 2).min(MOST);
                store(c, &mut touched).await?;
                kept = 0;
            }
        }
        #[cfg(target_arch = "wasm32")]
        crate::rt::background().await;
    }
    store(c, &mut touched).await?;
    // Cut off, it looks like any end; only a whole one closes what it's packed in.
    if unpack.whole { Ok(true) } else { Err(Error::Network("the history was cut off".into())) }
}

/// One part, newest first, placed below what's here. Answers whether the chat is still where the
/// part goes on from: a sync, or a page asked for meanwhile, may have moved it.
async fn keep(c: &Client, room: &str, from: Option<String>, next: Option<String>, events: &[&RawValue], members: Vec<serde_json::Value>) -> bool {
    let mut recs = Vec::with_capacity(events.len());
    for raw in events {
        let mut rec = EvRecord { seq: 0, raw: raw.get().to_owned(), clear: None, shield: None, utd: None, txn: None, redacted_by: None };
        crate::crypto::decrypt_record(c, room, &mut rec).await;
        recs.push(rec);
    }
    let ids: Vec<_> = recs.iter().map(|e| crate::sync::event_id_of(&e.raw)).collect();
    // Only where there's something older can a part overlap what's stored.
    let older = c.with_room(room, |r| chunks::next_to_fill(&r.rec).unwrap_or(0) > 0).unwrap_or(false);
    let stored = if older { paginate::positions(c, room, &ids).await.unwrap_or_default() } else { Default::default() };
    paginate::absorb_members(c, room, &members);
    c.with_room_mut(room, |r| {
        let i = match &from {
            Some(token) => {
                let Some(i) = chunks::next_to_fill(&r.rec).filter(|i| r.rec.chunks[*i].back.as_ref() == Some(token)) else { return false };
                i
            }
            None if r.rec.chunks.is_empty() => 0,
            None => return false,
        };
        let mut placed = chunks::apply_back(&mut r.rec, i, recs, &ids, next.as_deref(), &stored);
        send::claim(c, room, &mut placed);
        for ev in r.place(placed) {
            if crate::sync::bumps(&ev) {
                r.rec.activity = r.rec.activity.max(ev.ts);
            }
        }
        // Joined to what was stored before: the rest of the stream is known.
        r.rec.chunks.get(i).is_none_or(|k| k.back == next)
    })
    .unwrap_or(false)
}

async fn store(c: &Client, rooms: &mut BTreeSet<String>) -> Result<()> {
    if rooms.is_empty() {
        return Ok(());
    }
    c.park(rooms.iter().map(String::as_str));
    let mut batch = crate::store::Batch::default();
    send::write_queue(c, &mut batch)?;
    c.persist(batch, false).await?;
    c.refresh(rooms);
    rooms.clear();
    super::came(c);
    Ok(())
}

/// Whole lines of a zstd stream, as its bytes come.
struct Unpacker {
    zstd: zstd::stream::raw::Decoder<'static>,
    rest: Vec<u8>,
    /// What came so far is all of it, as far as the packing says.
    whole: bool,
}

impl Unpacker {
    fn new() -> Result<Unpacker> {
        Ok(Unpacker { zstd: zstd::stream::raw::Decoder::new().map_err(|e| Error::Network(e.to_string()))?, rest: Vec::new(), whole: false })
    }

    fn lines(&mut self, mut bytes: &[u8]) -> Result<Vec<Vec<u8>>> {
        use zstd::stream::raw::Operation;
        let mut out = vec![0; 256 * 1024];
        loop {
            let s = self.zstd.run_on_buffers(bytes, &mut out).map_err(|e| Error::Network(e.to_string()))?;
            self.rest.extend_from_slice(&out[..s.bytes_written]);
            bytes = &bytes[s.bytes_read..];
            self.whole = s.remaining == 0;
            // A full buffer may have more behind it.
            if bytes.is_empty() && s.bytes_written < out.len() {
                break;
            }
        }
        let Some(end) = self.rest.iter().rposition(|b| *b == b'\n') else { return Ok(vec![]) };
        let tail = self.rest.split_off(end + 1);
        let whole = std::mem::replace(&mut self.rest, tail);
        Ok(whole.split(|b| *b == b'\n').filter(|l| !l.is_empty()).map(<[u8]>::to_vec).collect())
    }
}

#[test]
fn lines_come_whole_however_the_bytes_do() {
    use std::io::Write;
    let mut e = zstd::stream::write::Encoder::new(Vec::new(), 3).unwrap();
    let lines: Vec<String> = (0..300).map(|i| format!("{{\"room\":{i},\"events\":[\"{}\"]}}", "x".repeat(i * 7))).collect();
    let mut sent = Vec::new();
    for l in &lines {
        e.write_all(l.as_bytes()).unwrap();
        e.write_all(b"\n").unwrap();
        e.flush().unwrap();
        sent.append(e.get_mut());
    }
    for size in [1, 100, 4096, sent.len()] {
        let mut u = Unpacker::new().unwrap();
        let got: Vec<Vec<u8>> = sent.chunks(size).flat_map(|p| u.lines(p).unwrap()).collect();
        assert_eq!(got.len(), lines.len());
        assert!(!u.whole);
        assert!(got.iter().zip(&lines).all(|(a, b)| a == b.as_bytes()));
    }
    sent.extend(e.finish().unwrap());
    let mut u = Unpacker::new().unwrap();
    u.lines(&sent).unwrap();
    assert!(u.whole);
}
