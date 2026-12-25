//! One SQLite transaction per durable engine frame. The fast path for a run
//! of ordinary messages is one prepared UPSERT per event. Edits, redactions,
//! deletes and repeated positions are ordering barriers.
use super::{
    Batch, Codec, Text, Write, clear_events, encode, hash, link, order_key, refresh_message, room_n,
};
use aza_store::rusqlite::{Connection, Result, params};
use std::collections::HashSet;

const PUT: &str = "
    INSERT INTO events (n,room,seq,h,utd,body,sender,ts,emotes,v)
    VALUES (?1,?2,?3,?4,?5,?6,?7,?8,?9,?10)
    ON CONFLICT(room,seq) DO UPDATE SET h=excluded.h, utd=excluded.utd,
        body=excluded.body, sender=excluded.sender, ts=excluded.ts,
        emotes=excluded.emotes, v=excluded.v
    ON CONFLICT(n) DO NOTHING";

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

fn events(tx: &Connection, room: i64, run: &mut Vec<Write>, codec: Option<&Codec>) -> Result<()> {
    let mut relations = tx
        .prepare_cached("SELECT 1 FROM message_links WHERE room=?1 LIMIT 1")?
        .exists([room])?;
    // Many can be sent in one eighth of a second, a bridge's history above all. What's older than
    // what is here goes below it then, and what's newer above: in the order it was said.
    let newest = run.iter().filter_map(|op| match op { Write::Event { seq, .. } => Some(*seq), _ => None }).max();
    let older = tx
        .prepare_cached("SELECT 1 FROM events WHERE room=?1 AND seq>?2 LIMIT 1")?
        .exists(params![room, newest])?;
    let mut positions = HashSet::new();
    // FTS accepts ascending rowids into the same segment. A history response
    // is newest first. Preserve its logical order in seq, sorting only the
    // physical writes of an independent run to avoid tiny index segments.
    let reorder = !relations
        && run.len() > 1
        && run.iter().all(|op| match op {
            Write::Event { seq, text, .. } => {
                !matches!(text, Some(Text::Relation { .. })) && positions.insert(*seq)
            }
            _ => false,
        });
    let mut rows: Vec<_> = run
        .drain(..)
        .map(|op| {
            let Write::Event {
                room: _,
                seq,
                id,
                ts,
                utd,
                v,
                text,
            } = op
            else {
                unreachable!()
            };
            let fingerprint = hash(&id);
            (
                ts,
                fingerprint,
                seq,
                id,
                utd,
                v,
                text,
            )
        })
        .collect();
    if reorder && !rows.is_sorted_by_key(|row| row.0) {
        rows.sort_by_key(|row| row.0);
    }
    let mut put = tx.prepare_cached(PUT)?;
    let mut keys: Vec<i64> = rows.iter().map(|row| order_key(row.0)).collect();
    if reorder && older {
        let mut above = i64::MAX;
        for key in keys.iter_mut().rev() {
            *key = free(tx, (*key).min(above - 1), true)?;
            above = *key;
        }
    }
    let mut last = i64::MIN;
    for ((_, fingerprint, seq, id, utd, v, text), mut key) in rows.into_iter().zip(keys) {
        let (body, sender, ts, emotes) = match &text {
            Some(Text::Put {
                sender,
                ts,
                body,
                emotes,
            }) => (Some(body), Some(sender), Some(*ts as i64), emotes.as_ref()),
            _ => (None, None, None, None),
        };
        let blob = encode(codec, v);
        if reorder {
            key = key.max(last.saturating_add(1));
        }
        // Replacements keep their row number.
        while put.execute(params![
            key,
            room,
            seq,
            fingerprint,
            utd,
            body,
            sender,
            ts,
            emotes,
            blob
        ])? == 0
        {
            key = free(tx, key, older)?;
        }
        last = key;
        if relations {
            refresh_message(tx, codec, room, &id)?;
        }
        if let Some(Text::Relation { target }) = text {
            link(tx, codec, room, &target, seq)?;
            relations = true;
        }
    }
    Ok(())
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
