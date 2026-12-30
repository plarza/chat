//! One SQLite transaction per durable engine frame. A run of one room's events is one prepared
//! UPSERT each, then what they say about each other; deletes are ordering barriers.
use super::{
    Batch, Codec, Text, Write, clear_events, encode, hash, order_key, packs, pages, linked, refresh_message, said, Said, WORDS, room_n, unpack,
};
use crate::model::{EvRecord, Event};
use aza_store::rusqlite::{Connection, Result, params};
use std::collections::HashMap;
use std::rc::Rc;

/// Of a page's 256 events, as few as are worth storing in one piece.
const TOGETHER: usize = 32;

const PUT: &str = "
    INSERT INTO events (n,room,seq,h,utd,body,sender,ts,emotes,v)
    VALUES (?1,?2,?3,?4,?5,?6,?7,?8,?9,?10)
    ON CONFLICT(room,seq) DO UPDATE SET h=excluded.h, utd=excluded.utd,
        body=excluded.body, sender=excluded.sender, ts=excluded.ts,
        emotes=excluded.emotes, v=excluded.v
    ON CONFLICT(n) DO NOTHING";

/// An event that's here already and says the same words: what's new of it, and no more. Naming the
/// text at all has the index take it out and put it in again.
const AGAIN: &str = "
    UPDATE events SET h=?3, utd=?4, sender=?6, ts=?7, emotes=?8, v=?9
    WHERE room=?1 AND seq=?2 AND body IS ?5";

/// Inside the transaction the store has open.
pub(super) fn write(tx: &Connection, batch: Batch, codec: Option<&Codec>) -> Result<()> {
    let mut run = Vec::new();
    let mut input = batch.writes.into_iter().peekable();
    while let Some(op) = input.next() {
        match op {
            Write::Event { ref room, .. } => {
                let id = room.clone();
                let number = room_n(tx, &id)?;
                run.push(op);
                while matches!(input.peek(),Some(Write::Event{room,..}) if room == &id) {
                    run.push(input.next().unwrap());
                }
                events(tx, number, &mut run, codec)?;
            }
            Write::Room(id, blob) => {
                room_n(tx, &id)?;
                tx.prepare_cached("UPDATE rooms SET v=?2 WHERE id=?1")?
                    .execute(params![id, blob])?;
            }
            Write::DelRoom(id) => {
                clear_events(tx, &id)?;
                tx.prepare_cached("DELETE FROM import WHERE k=?1")?
                    .execute([&id])?;
                tx.prepare_cached("DELETE FROM rooms WHERE id=?1")?
                    .execute([id])?;
            }
            Write::DelEvent(id, seq) => {
                tx.prepare_cached("UPDATE pages SET fresh=0 WHERE room=(SELECT n FROM rooms WHERE id=?1) AND at=?2>>8")?
                    .execute(params![id, seq])?;
                tx.prepare_cached(
                    "DELETE FROM events WHERE room=(SELECT n FROM rooms WHERE id=?1) AND seq=?2",
                )?
                .execute(params![id, seq])?;
            }
            Write::ClearEvents(id) => {
                clear_events(tx, &id)?;
            }
            Write::Meta(key, blob) => {
                tx.prepare_cached("INSERT OR REPLACE INTO meta(k,v) VALUES (?1,?2)")?
                    .execute(params![key, blob])?;
            }
            Write::DelMeta(key) => {
                tx.prepare_cached("DELETE FROM meta WHERE k=?1")?
                    .execute([key])?;
            }
            Write::File(key, bytes) => {
                tx.prepare_cached("INSERT OR REPLACE INTO files(k,v) VALUES (?1,?2)")?
                    .execute(params![key, bytes.as_slice()])?;
            }
            Write::DelFile(key) => {
                tx.prepare_cached("DELETE FROM files WHERE k=?1")?
                    .execute([key])?;
            }
        }
    }
    Ok(())
}

/// A run of one room's events. They're written in the order of their row numbers, whatever order
/// they came in: the search index takes rows that ascend into one segment, and starts another for
/// each that doesn't, which for history read newest first was one a message. What they say about
/// each other (edits, redactions) is worked out once they're all in.
fn events(tx: &Connection, room: i64, run: &mut Vec<Write>, codec: Option<&Codec>) -> Result<()> {
    // Many can be sent in one eighth of a second, a bridge's history above all. What's older than
    // what is here goes below it then, and what's newer above: in the order it was said.
    let newest = run.iter().filter_map(|op| match op { Write::Event { seq, .. } => Some(*seq), _ => None }).max();
    let older = tx
        .prepare_cached("SELECT 1 FROM events WHERE room=?1 AND seq>?2 LIMIT 1")?
        .exists(params![room, newest])?;
    let mut last_of = HashMap::with_capacity(run.len());
    for (i, op) in run.iter().enumerate() {
        if let Write::Event { seq, .. } = op {
            last_of.insert(*seq, i);
        }
    }
    let mut rows: Vec<Row> = Vec::with_capacity(run.len());
    let mut about = Vec::with_capacity(run.len());
    for (i, op) in run.drain(..).enumerate() {
        let Write::Event { room: _, seq, id, ts, utd, v, text, about: says } = op else { unreachable!() };
        let h = hash(&id);
        about.push((seq, h, says));
        // Stored twice in one run, the later version of it counts.
        if last_of.get(&seq) == Some(&i) {
            rows.push(Row { key: order_key(ts), ts, h, seq, id, utd, v, text });
        }
    }
    rows.sort_by_key(|r| (r.ts, r.seq));
    if older {
        let mut above = i64::MAX;
        for r in rows.iter_mut().rev() {
            r.key = free(tx, r.key.min(above - 1), true)?;
            above = r.key;
        }
    }
    let elsewhere = settle(tx, codec, room, &mut rows)?;
    // A page that comes whole, or nearly, is stored in one piece.
    let mut whole: HashMap<i64, Vec<usize>> = HashMap::new();
    for (i, r) in rows.iter().enumerate() {
        whole.entry(pages::page_of(r.seq)).or_default().push(i);
    }
    whole.retain(|_, of| of.len() >= TOGETHER);
    let mut packed = std::collections::HashSet::new();
    for (at, mut of) in whole {
        if tx.prepare_cached("SELECT 1 FROM packs WHERE room=?1 AND at=?2")?.exists(params![room, at])? {
            continue;
        }
        of.sort_by_key(|i| rows[*i].seq);
        let all: Vec<_> = of.iter().map(|i| (rows[*i].seq, &rows[*i].v[..])).collect();
        packs::write(tx, room, at, &all)?;
        packed.extend(of.iter().map(|i| rows[*i].seq));
    }
    // Those that aren't here yet go into the search index together, and not each by itself.
    let ends = rows.iter().map(|r| r.seq).min().zip(newest);
    let here: std::collections::HashSet<i64> = tx.prepare_cached("SELECT seq FROM events WHERE room=?1 AND seq>=?2 AND seq<=?3")?
        .query_map(params![room, ends.map(|e| e.0), ends.map(|e| e.1)], |r| r.get(0))?.collect::<Result<_>>()?;
    let mut put = || put_all(tx, room, &mut rows, codec, &packed, &here, older);
    if about.len() > 1 { WORDS.fill(tx, put)? } else { drop(put()?) }

    for r in &rows {
        if let Some(Text::Relation { target }) = &r.text {
            tx.prepare_cached("INSERT OR IGNORE INTO message_links (room, target, seq) VALUES (?1, ?2, ?3)")?
                .execute(params![room, target, r.seq])?;
        }
    }
    for id in elsewhere {
        refresh_message(tx, codec, room, &id)?;
    }
    pages::stored(tx, room, &about)
}

/// What these events say once everything known about them counts: their edits and redactions, in
/// this run or stored before. It's settled before they're written, as writing a message again
/// takes the search index as long as a whole run does. Answers which messages, not in this run,
/// say something else now.
fn settle(tx: &Connection, codec: Option<&Codec>, room: i64, rows: &mut [Row]) -> Result<Vec<String>> {
    let parsed = |v: &[u8]| unpack::<EvRecord>(v).ok().and_then(Event::parse).map(Rc::new);
    let at: HashMap<String, usize> = rows.iter().enumerate().map(|(i, r)| (r.id.clone(), i)).collect();
    let mut related: HashMap<String, Vec<Rc<Event>>> = HashMap::new();
    for r in rows.iter() {
        if let Some(Text::Relation { target }) = &r.text && let Some(ev) = parsed(&r.v) {
            related.entry(target.clone()).or_default().push(ev);
        }
    }
    let mut elsewhere: Vec<String> = related.keys().filter(|id| !at.contains_key(*id)).cloned().collect();
    // An edit that comes here deleted already (sync marks it so as it reads the deletion): its message says what it said before.
    for r in rows.iter().filter(|r| r.text.is_none() && r.v.windows(9).any(|w| w == b"m.replace")) {
        if let Some(ev) = parsed(&r.v).filter(|e| e.redacted)
            && let Ok(raw) = serde_json::from_str::<serde_json::Value>(&ev.rec.raw)
            && raw["content"]["m.relates_to"]["rel_type"] == "m.replace"
            && let Some(id) = raw["content"]["m.relates_to"]["event_id"].as_str()
            && !at.contains_key(id)
        {
            elsewhere.push(id.to_owned());
        }
    }
    if tx.prepare_cached("SELECT 1 FROM message_links WHERE room=?1 LIMIT 1")?.exists([room])? {
        let mut waiting = tx.prepare_cached("SELECT 1 FROM message_links WHERE room=?1 AND target=?2 LIMIT 1")?;
        for r in rows.iter() {
            if waiting.exists(params![room, r.id])? {
                // One that's stored again counts as it comes now.
                let stored = linked(tx, codec, room, &r.id)?.into_iter().filter(|e| !at.contains_key(&e.event_id)).map(Rc::new);
                related.entry(r.id.clone()).or_default().extend(stored);
            }
        }
    }
    // Redactions first: an edit that's gone doesn't count for its message.
    let mut gone = HashMap::new();
    for (id, about) in &related {
        let Some(r) = at.get(id).map(|i| &mut rows[*i]) else { continue };
        let Some(ev) = parsed(&r.v).filter(|e| !e.redacted) else { continue };
        if let Said::Gone(rec) = said(&ev, about)? {
            r.v = rec;
            r.utd = None;
            if matches!(r.text, Some(Text::Put { .. })) {
                r.text = None;
            }
            if let Some(ev) = parsed(&r.v) {
                gone.insert(id.clone(), ev);
            }
        }
    }
    for (id, about) in &mut related {
        let Some(r) = at.get(id).map(|i| &mut rows[*i]).filter(|_| !gone.contains_key(id)) else { continue };
        for e in about.iter_mut() {
            if let Some(now) = gone.get(&e.event_id) {
                *e = now.clone();
            }
        }
        let Some(ev) = parsed(&r.v).filter(|e| !e.redacted) else { continue };
        if let Said::Now(text) = said(&ev, about)? {
            r.text = text.map(|(body, emotes)| Text::Put { sender: ev.sender.clone(), ts: ev.ts, body, emotes });
        }
    }
    Ok(elsewhere)
}

/// Puts the rows in, and answers the numbers of those that are new.
fn put_all(tx: &Connection, room: i64, rows: &mut [Row], codec: Option<&Codec>, packed: &std::collections::HashSet<i64>, here: &std::collections::HashSet<i64>, older: bool) -> Result<Vec<i64>> {
    let mut put = tx.prepare_cached(PUT)?;
    let mut last = i64::MIN;
    let mut new = Vec::with_capacity(rows.len());
    for r in rows {
        let (body, sender, ts, emotes) = match &r.text {
            Some(Text::Put { sender, ts, body, emotes }) => (Some(body), Some(sender), Some(*ts as i64), emotes.as_ref()),
            _ => (None, None, None, None),
        };
        let v = std::mem::take(&mut r.v);
        let blob = if packed.contains(&r.seq) { packs::PACKED.to_vec() } else { encode(codec, v) };
        let known = here.contains(&r.seq);
        if known && tx.prepare_cached(AGAIN)?.execute(params![room, r.seq, r.h, r.utd, body, sender, ts, emotes, blob])? == 1 {
            continue;
        }
        let mut key = r.key.max(last.saturating_add(1));
        // Replacements keep their row number.
        while put.execute(params![key, room, r.seq, r.h, r.utd, body, sender, ts, emotes, blob])? == 0 {
            key = free(tx, key, older)?;
        }
        last = key;
        if !known {
            new.push(key);
        }
    }
    Ok(new)
}

struct Row {
    key: i64,
    ts: u64,
    h: i64,
    seq: i64,
    id: String,
    utd: Option<String>,
    v: Vec<u8>,
    text: Option<Text>,
}

/// The nearest row number nobody has, from this one on.
fn free(tx: &Connection, key: i64, down: bool) -> Result<i64> {
    if !tx.prepare_cached("SELECT 1 FROM events WHERE n=?1")?.exists([key])? {
        return Ok(key);
    }
    let end = if down {
        "SELECT e.n-1 FROM events e WHERE e.n<=?1 AND NOT EXISTS (SELECT 1 FROM events x WHERE x.n=e.n-1) ORDER BY e.n DESC LIMIT 1"
    } else {
        "SELECT e.n+1 FROM events e WHERE e.n>=?1 AND NOT EXISTS (SELECT 1 FROM events x WHERE x.n=e.n+1) ORDER BY e.n LIMIT 1"
    };
    tx.prepare_cached(end)?.query_row([key], |r| r.get(0))
}
