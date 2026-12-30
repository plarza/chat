//! Local search. Every restriction and the exact cursor always come before the page's limit, and
//! only the rows of the page have their events read.
use super::{Codec, Hit, hash, order_key, pages, room_n_of};
use crate::timeline::item::{Content, File};
use aza_store::rusqlite::{Connection, OptionalExtension, Result, params, params_from_iter, types::Value};
use aza_store::text::Search;
use std::collections::{BTreeSet, HashSet};

/// What a message can be asked to be, beside what it says.
#[derive(Clone, Copy, Debug, PartialEq, Eq, serde::Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Is {
    /// Or a video.
    Photo,
    Link,
    File,
    Voice,
}

#[derive(Default)]
pub struct Request {
    pub term: String,
    pub rooms: Option<Vec<String>>,
    pub ignored: BTreeSet<String>,
    pub before: Option<i64>,
    pub limit: u32,
    /// Only what they said.
    pub sender: Option<String>,
    /// From this moment on, and before this one.
    pub from: Option<u64>,
    pub to: Option<u64>,
    /// Any of these; none is all.
    pub is: Vec<Is>,
}

/// Row numbers go by the time, but a burst runs on past its own.
const BURST: i64 = 4096;

impl Request {
    pub fn run(&self, db: &Connection, codec: Option<&Codec>) -> Result<Vec<Hit>> {
        let mut hits = if self.is.is_empty() || self.is.contains(&Is::Link) { self.said(db, codec)? } else { vec![] };
        if self.is.iter().any(|i| *i != Is::Link) {
            hits.extend(self.sent(db, codec)?);
            hits.sort_by_key(|h| std::cmp::Reverse(h.cursor));
            // A photo with a link under it is both.
            hits.dedup_by_key(|h| h.cursor);
            hits.truncate(self.limit as usize);
        }
        Ok(hits)
    }

    /// Among what messages say.
    fn said(&self, db: &Connection, codec: Option<&Codec>) -> Result<Vec<Hit>> {
        let links = !self.is.is_empty();
        // Every link has this in it, and the index knows where.
        let term = if links && self.term.trim().is_empty() { "http" } else { &self.term };
        let mut search = Search::inside(term);
        let mut conditions = String::new();
        let mut more: Vec<Value> = Vec::new();
        match self.rooms.as_deref() {
            Some([]) => return Ok(vec![]),
            // The room is part of the index.
            Some([id]) => {
                let Some(n) = room_n_of(db, id)? else { return Ok(vec![]) };
                if search.is_empty() {
                    conditions.push_str(" AND e.room = ?");
                    more.push(n.into());
                }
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
        if let Some(sender) = &self.sender {
            conditions.push_str(" AND e.sender = ?");
            more.push(sender.clone().into());
        }
        if links {
            conditions.push_str(" AND (e.body LIKE '%http://%' OR e.body LIKE '%https://%')");
        }
        let query = search.query();
        let key = if query.is_some() { "f.rowid" } else { "e.n" };
        if let Some(from) = self.from {
            conditions.push_str(&format!(" AND e.ts >= ? AND {key} >= ?"));
            more.extend([Value::from(from.min(1 << 52) as i64), (order_key(from) - BURST).into()]);
        }
        if let Some(to) = self.to {
            conditions.push_str(&format!(" AND e.ts < ? AND {key} < ?"));
            more.extend([Value::from(to.min(1 << 52) as i64), (order_key(to) + BURST).into()]);
        }
        if let Some(before) = self.before {
            conditions.push_str(&format!(" AND {key} < ?"));
            more.push(before.into());
        }
        let (tables, mut args): (_, Vec<Value>) = match query {
            Some(q) => ("words f CROSS JOIN events e ON e.n = f.rowid JOIN rooms r ON r.n = e.room WHERE f.words MATCH ? AND holds(?, e.body)", vec![q.into(), search.typed().to_owned().into()]),
            // Nothing to look for but who and when.
            None if self.narrow() => ("events e JOIN rooms r ON r.n = e.room WHERE e.body IS NOT NULL", vec![]),
            None => return Ok(vec![]),
        };
        args.append(&mut more);
        args.push(i64::from(self.limit).into());
        let mut stmt = db.prepare_cached(&format!("SELECT r.id, e.sender, e.ts, e.body, e.emotes, e.n, e.room, e.seq, e.v FROM {tables}{conditions} ORDER BY {key} DESC LIMIT ?"))?;
        let mut rows = stmt.query(params_from_iter(args))?;
        let events = super::packs::Events::new(db, codec);
        let mut hits = Vec::new();
        while let Some(row) = rows.next()? {
            let Some(id) = events.of(row, 6)?.and_then(|ev| crate::sync::event_id_of(&ev.raw)) else { continue };
            hits.push(Hit { room: row.get(0)?, sender: row.get(1)?, ts: row.get::<_, i64>(2)? as u64, body: row.get(3)?, emotes: row.get(4)?, cursor: row.get(5)?, id, still: None });
        }
        Ok(hits)
    }

    /// Anything but words was asked for.
    pub fn narrow(&self) -> bool {
        self.sender.is_some() || self.from.is_some() || self.to.is_some() || !self.is.is_empty()
    }

    fn asks(&self, kind: File) -> bool {
        self.is.iter().any(|i| match i {
            Is::Photo => matches!(kind, File::Image | File::Video),
            Is::File => matches!(kind, File::File | File::Audio),
            Is::Voice => kind == File::Voice,
            Is::Link => false,
        })
    }

    /// Among what was sent beside words. Pages say whether they have any, so only those that do are
    /// opened, the latest first, until no older one can have a later message.
    fn sent(&self, db: &Connection, codec: Option<&Codec>) -> Result<Vec<Hit>> {
        let only: Option<HashSet<i64>> = match self.rooms.as_deref() {
            None => None,
            Some(ids) => Some(ids.iter().map(|id| room_n_of(db, id)).collect::<Result<Vec<_>>>()?.into_iter().flatten().collect()),
        };
        let words = !self.term.trim().is_empty();
        let mut pages = pages::with_media(db, only.as_ref(), self.is.contains(&Is::Photo), self.is.iter().any(|i| matches!(i, Is::File | Is::Voice)))?;
        pages.retain(|p| self.before.is_none_or(|b| p.first - BURST < b) && self.to.is_none_or(|t| p.first - BURST < order_key(t)) && self.from.is_none_or(|f| p.last + BURST >= order_key(f)));
        pages.sort_unstable_by_key(|p| std::cmp::Reverse(p.last));
        let mut hits: Vec<Hit> = Vec::new();
        for page in pages {
            if hits.len() >= self.limit as usize {
                hits.sort_by_key(|h| std::cmp::Reverse(h.cursor));
                hits.truncate(self.limit as usize);
                if hits.last().is_none_or(|h| h.cursor > page.last + BURST) {
                    break;
                }
            }
            for row in pages::rows_of(db, codec, page.room, page.at)? {
                let Some(m) = row.message() else { continue };
                let (Some(id), Content::Media { kind, filename, caption, .. }) = (&m.event_id, &m.content) else { continue };
                if !self.asks(*kind)
                    || self.ignored.contains(&m.sender)
                    || self.sender.as_ref().is_some_and(|s| *s != m.sender)
                    || self.from.is_some_and(|f| m.ts < f)
                    || self.to.is_some_and(|t| m.ts >= t)
                {
                    continue;
                }
                let caption = caption.as_deref().unwrap_or_default();
                if words && !db.prepare_cached("SELECT holds(?1, ?2)")?.query_row(params![self.term, format!("{caption} {filename}")], |r| r.get::<_, bool>(0))? {
                    continue;
                }
                let Some(cursor) = db.prepare_cached("SELECT n FROM events WHERE h = ?1 AND room = ?2")?.query_row(params![hash(id), page.room], |r| r.get::<_, i64>(0)).optional()? else { continue };
                if self.before.is_some_and(|b| cursor >= b) {
                    continue;
                }
                let room = db.prepare_cached("SELECT id FROM rooms WHERE n = ?1")?.query_row([page.room], |r| r.get(0))?;
                hits.push(Hit { cursor, id: id.clone(), room, sender: m.sender.clone(), ts: m.ts, body: m.content.preview(), emotes: None, still: m.content.thumbnail().map(str::to_owned) });
            }
        }
        hits.sort_by_key(|h| std::cmp::Reverse(h.cursor));
        hits.truncate(self.limit as usize);
        Ok(hits)
    }
}
