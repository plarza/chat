//! Local search. Filtering by room, ignored senders and the exact cursor always comes before the
//! page's limit, and only the rows of the page have their events read.
use super::{Codec, Hit, room_n_of};
use aza_store::rusqlite::{Connection, Result, params_from_iter, types::Value};
use aza_store::text::Search;
use std::collections::BTreeSet;

pub(super) struct Request {
    pub term: String,
    pub rooms: Option<Vec<String>>,
    pub ignored: BTreeSet<String>,
    pub before: Option<i64>,
    pub limit: u32,
}

impl Request {
    pub fn run(&self, db: &Connection, codec: Option<&Codec>) -> Result<Vec<Hit>> {
        let mut search = Search::inside(&self.term);
        let mut conditions = String::new();
        let mut more: Vec<Value> = Vec::new();
        match self.rooms.as_deref() {
            Some([]) => return Ok(vec![]),
            // The room is part of the index.
            Some([id]) => {
                let Some(n) = room_n_of(db, id)? else { return Ok(vec![]) };
                search = search.within("room", n);
            }
            Some(ids) => {
                conditions.push_str(" AND e.room IN (SELECT n FROM rooms WHERE id IN (SELECT value FROM json_each(?)))");
                more.push(serde_json::json!(ids).to_string().into());
            }
            None => {}
        }
        if !self.ignored.is_empty() {
            conditions.push_str(" AND e.sender NOT IN (SELECT value FROM json_each(?))");
            more.push(serde_json::json!(self.ignored).to_string().into());
        }
        if let Some(before) = self.before {
            conditions.push_str(" AND f.rowid < ?");
            more.push(before.into());
        }
        let Some(query) = search.query() else { return Ok(vec![]) };
        let mut args: Vec<Value> = vec![query.into(), search.typed().to_owned().into()];
        args.append(&mut more);
        args.push(i64::from(self.limit).into());
        let mut stmt = db.prepare_cached(&format!(
            "SELECT r.id, e.sender, e.ts, e.body, e.emotes, e.n, e.room, e.seq, e.v
             FROM words f CROSS JOIN events e ON e.n = f.rowid JOIN rooms r ON r.n = e.room
             WHERE f.words MATCH ? AND holds(?, e.body){conditions} ORDER BY f.rowid DESC LIMIT ?"
        ))?;
        let mut rows = stmt.query(params_from_iter(args))?;
        let events = super::packs::Events::new(db, codec);
        let mut hits = Vec::new();
        while let Some(row) = rows.next()? {
            let Some(id) = events.of(row, 6)?.and_then(|ev| crate::sync::event_id_of(&ev.raw)) else { continue };
            hits.push(Hit { room: row.get(0)?, sender: row.get(1)?, ts: row.get::<_, i64>(2)? as u64, body: row.get(3)?, emotes: row.get(4)?, cursor: row.get(5)?, id });
        }
        Ok(hits)
    }
}
