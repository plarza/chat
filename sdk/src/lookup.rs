//! Local search selects candidates before reading event blobs. Filtering by
//! room, ignored senders and the exact cursor always precedes the page limit.
use super::{Codec, Hit, event_of, room_n_of};
use rusqlite::{Connection, Result, params_from_iter, types::Value};
use std::collections::BTreeSet;

pub(super) struct Request {
    pub words: Vec<String>,
    pub rooms: Option<Vec<String>>,
    pub ignored: BTreeSet<String>,
    pub before: Option<i64>,
    pub limit: u32,
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub(super) enum Access {
    Auto,
    #[cfg(test)]
    Legacy,
    Rows,
    Index,
    IndexFirst,
}

impl Request {
    /// A common term is faster to match directly against the newest rows.
    /// Bound the estimate by both row count and bytes, independent of room size.
    /// The estimate only chooses a plan. Both paths still check every filter.
    fn frequent(&self, db: &Connection, room: i64) -> Result<bool> {
        if !db
            .prepare_cached(
                "SELECT 1 FROM events WHERE room=? AND body IS NOT NULL LIMIT 1 OFFSET 48",
            )?
            .exists([room])?
        {
            return Ok(true);
        }
        let mut sample = db.prepare_cached(
            "SELECT substr(body,1,256) FROM events WHERE room=? AND n<? AND body IS NOT NULL ORDER BY n DESC LIMIT 8"
        )?;
        let mut rows = sample.query([room, self.before.unwrap_or(i64::MAX)])?;
        let mut matched = 0;
        let mut seen = 0;
        while let Some(row) = rows.next()? {
            seen += 1;
            let text = crate::search::fold(row.get_ref(0)?.as_str().unwrap_or_default());
            if self.words.iter().all(|w| text.contains(w)) {
                matched += 1;
                if matched >= 3 {
                    return Ok(true);
                }
            }
        }
        Ok(seen < 8)
    }

    pub fn run(
        &self,
        db: &Connection,
        codec: Option<&Codec>,
        mut access: Access,
    ) -> Result<Vec<Hit>> {
        let mut args: Vec<Value> = Vec::new();
        let mut conditions = vec!["e.body IS NOT NULL"];
        let mut single = None;
        match self.rooms.as_deref() {
            Some([]) => return Ok(vec![]),
            Some([id]) => {
                let Some(number) = room_n_of(db, id)? else {
                    return Ok(vec![]);
                };
                single = Some(number);
                conditions.push("e.room = ?");
                args.push(number.into());
            }
            Some(ids) => {
                conditions.push(
                    "e.room IN (SELECT n FROM rooms WHERE id IN (SELECT value FROM json_each(?)))",
                );
                args.push(serde_json::json!(ids).to_string().into());
            }
            None => {}
        }
        if !self.ignored.is_empty() {
            conditions.push("e.sender NOT IN (SELECT value FROM json_each(?))");
            args.push(serde_json::json!(self.ignored).to_string().into());
        }
        #[cfg(test)]
        if access == Access::Legacy {
            access = if let Some(n) = single
                && !db.prepare_cached("SELECT 1 FROM events WHERE room=? AND body IS NOT NULL LIMIT 1 OFFSET 20000")?.exists([n])? {
                Access::Rows
            } else { Access::Index };
        }
        // Two covering-index seeks give exact bounds on the rowids the
        // trigram iterator needs to visit. Room identity remains a separate
        // predicate because other rooms may interleave inside that interval.
        if access == Access::Auto {
            access = if let Some(room) = single
                && self.words.iter().any(|w| w.chars().nth(2).is_some())
            {
                if self.frequent(db, room)? {
                    Access::Rows
                } else {
                    let (lo, hi) = db
                        .prepare_cached(
                            "SELECT (SELECT min(n) FROM events WHERE room=?1 AND body IS NOT NULL),
                            (SELECT max(n) FROM events WHERE room=?1 AND body IS NOT NULL)",
                        )?
                        .query_row([room], |r| {
                            Ok((r.get::<_, Option<i64>>(0)?, r.get::<_, Option<i64>>(1)?))
                        })?;
                    let (Some(lo), Some(hi)) = (lo, hi) else {
                        return Ok(vec![]);
                    };
                    conditions.push("f.rowid BETWEEN ? AND ?");
                    args.push(lo.into());
                    args.push(hi.into());
                    Access::IndexFirst
                }
            } else {
                Access::Index
            };
        }
        let mut indexed = Vec::new();
        for word in &self.words {
            if access == Access::Rows || word.chars().nth(2).is_none() {
                conditions.push("instr(fold(e.body), ?) > 0");
                args.push(word.clone().into());
            } else {
                indexed.push(format!("\"{}\"", word.replace('"', "\"\"")));
            }
        }
        let mut sql = String::from("SELECT r.id,e.sender,e.ts,e.body,e.emotes,e.v,e.n FROM ");
        if !indexed.is_empty() {
            sql.push_str(if access == Access::IndexFirst {
                "texts_fts f CROSS JOIN events e ON e.n=f.rowid"
            } else {
                "texts_fts f JOIN events e ON e.n=f.rowid"
            });
            conditions.push("texts_fts MATCH ?");
            args.push(indexed.join(" AND ").into());
        } else {
            sql.push_str("events e");
        }
        sql.push_str(" JOIN rooms r ON r.n=e.room WHERE ");
        sql.push_str(&conditions.join(" AND "));
        let cursor = if indexed.is_empty() { "e.n" } else { "f.rowid" };
        if let Some(before) = self.before {
            sql.push_str(&format!(" AND {cursor} < ?"));
            args.push(before.into());
        }
        sql.push_str(&format!(" ORDER BY {cursor} DESC LIMIT ?"));
        args.push(i64::from(self.limit).into());
        let mut stmt = db.prepare_cached(&sql)?;
        let mut rows = stmt.query(params_from_iter(args))?;
        let mut hits = Vec::new();
        while let Some(row) = rows.next()? {
            let blob = row.get_ref(5)?.as_blob().map_err(|e| {
                rusqlite::Error::FromSqlConversionFailure(
                    5,
                    rusqlite::types::Type::Blob,
                    Box::new(e),
                )
            })?;
            let Some(id) = event_of(codec, blob).and_then(|ev| crate::sync::event_id_of(&ev.raw))
            else {
                continue;
            };
            hits.push(Hit {
                room: row.get(0)?,
                sender: row.get(1)?,
                ts: row.get::<_, i64>(2)? as u64,
                body: row.get(3)?,
                emotes: row.get(4)?,
                cursor: row.get(6)?,
                id,
            });
        }
        Ok(hits)
    }
}

#[cfg(all(test, not(target_arch = "wasm32")))]
#[test]
#[ignore = "offline benchmark"]
fn query_plans() {
    use super::{Batch, EvRecord, Store};
    use std::time::Instant;
    tokio::runtime::Builder::new_current_thread().build().unwrap().block_on(async {
        let dir = std::env::temp_dir().join(format!("chat-query-plans-{}", std::process::id()));
        let store = Store::open(dir.to_str().unwrap(), &[8;32]).await.unwrap();
        let mut n = 0;
        for size in [25, 300, 3_000, 12_000, 24_000] {
            let room = format!("!{size}:test");
            let mut batch = Batch::default();
            for seq in 1..=size {
                n += 1;
                let term = if seq == 1 { "needle" } else { "normal" };
                let raw = serde_json::json!({
                    "event_id": format!("$event-{n}"), "sender":"@a:test",
                    "origin_server_ts": 1796989200000_u64+n, "type": "m.room.message",
                    "content": {"msgtype":"m.text","body":format!("Conversation {size}, message {seq}. A {term} day in the city.")}
                }).to_string();
                batch.event(&room, &EvRecord { seq, raw, clear:None, shield:None, utd:None, txn:None, redacted_by:None }).unwrap();
            }
            store.commit(batch,false).await.unwrap();
        }
        store.call(|db| {
            for size in [25, 300, 3_000, 12_000, 24_000] {
                for term in ["absent", "needle", "message", "city"] {
                    let query = Request { words:vec![term.into()], rooms:Some(vec![format!("!{size}:test")]),
                        ignored: Default::default(), before:None, limit:100 };
                    let plans = [Access::Rows, Access::Index, Access::IndexFirst, Access::Legacy, Access::Auto];
                    let mut samples = [const { Vec::new() }; 5];
                    let mut reference = None;
                    for i in 0..6 {
                        for j in 0..plans.len() {
                            let k = (i+j)%plans.len();
                            let t = Instant::now();
                            let hits = query.run(db, None, plans[k])?;
                            if i > 0 { samples[k].push(t.elapsed().as_micros()); }
                            let ids = hits.into_iter().map(|hit| hit.id).collect::<Vec<_>>();
                            if let Some(old) = &reference { assert_eq!(old, &ids); } else { reference = Some(ids); }
                        }
                    }
                    let medians = samples.map(|mut us| { us.sort_unstable(); us[2] });
                    println!("room={size} term={term} us rows/index/index-first/legacy/selected {medians:?}");
                }
            }
            Ok(())
        }).await.unwrap();
        store.close();
        std::fs::remove_dir_all(dir).unwrap();
    });
}
