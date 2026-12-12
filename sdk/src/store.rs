//! The account's own store: one SQLite database (SQLCipher: the whole file is encrypted, its
//! search index too), on OPFS in the browser and in the account's folder on iPhone.
//!
//! - `rooms`: each room's record, and a number its events go by (a room id is long; an event
//!   row says which room it's in with the number).
//! - `events`: every event of every room, by room and position; its id's 64-bit hash, to find
//!   it by; while it can't be read, the Megolm session it waits for; and for a message, what it
//!   says (`body`: an edit's text, if it was edited), who said it and when, for search.
//! - `message_links`: where the edits and redactions of a message are in its room.
//! - `texts_fts`: the search index over those bodies (FTS5, trigram: any part of a word matches,
//!   in any script, accents and case aside). An edit's text replaces what it edits, even when it
//!   arrives first (history is read newest first); a redaction takes it out.
//! - `meta` and `media`: small values, and media kept on the device.
//! - Events are compressed (zstd) with a dictionary trained on the account's own, once there are
//!   enough of them: a few hundred bytes of JSON each, too small to compress on their own. Each
//!   row's first byte says how it's stored; those stored before the dictionary are compressed
//!   again in the background (`compact`), then the file packed.
//!
//! A write is one transaction: a sync response's rooms, events, their text and the position it
//! moved to commit together or not at all.

use std::rc::Rc;

use rusqlite::{Connection, OptionalExtension, Transaction, params};
use serde::Serialize;
use serde::de::DeserializeOwned;

use crate::error::{Error, Result};
use crate::model::{EvRecord, Event, RoomRecord};
use crate::rt;

/// What a message adds to, or takes from, the search index.
#[derive(Clone, Debug)]
pub enum Text {
    /// A message's own text.
    Put { sender: String, ts: u64, body: String, emotes: Option<String> },
    /// An edit or a redaction. Its event is the source of truth.
    Relation { target: String },
}

enum Write {
    Meta(String, Vec<u8>),
    DelMeta(String),
    Room(String, Vec<u8>),
    DelRoom(String),
    Event { room: String, seq: i64, id: String, ts: u64, utd: Option<String>, v: Vec<u8>, text: Option<Text> },
    DelEvent(String, i64),
    ClearEvents(String),
    Media(String, std::sync::Arc<Vec<u8>>),
    DelMedia(String),
}

pub struct Store {
    db: rt::Db,
    pub name: String,
    codec: std::sync::Arc<std::sync::RwLock<Option<std::sync::Arc<Codec>>>>,
}

/// An event row's first byte: how the rest is stored.
const RAW: u8 = 0;
const ZSTD: u8 = 1;
/// Events stored before the dictionary is trained, and how many of them train it.
const TRAIN_AT: i64 = 2000;
const SAMPLES: u32 = 4000;
const DICT_BYTES: usize = 64 * 1024;
/// zstd's level: fast to write, and the dictionary does most of the work.
const LEVEL: i32 = 3;

/// The account's dictionary, to compress and decompress events with.
pub struct Codec {
    // The database owner reuses the contexts for every row; allocating zstd's
    // workspace once per message dominates short reads. No plaintext is shared
    // between accounts. Each frame is still independently decodable.
    enc: std::sync::Mutex<zstd::bulk::Compressor<'static>>,
    dec: std::sync::Mutex<zstd::bulk::Decompressor<'static>>,
}

impl Codec {
    fn new(dict: &[u8]) -> Result<Codec> {
        Ok(Codec {
            enc: std::sync::Mutex::new(zstd::bulk::Compressor::with_dictionary(LEVEL, dict).map_err(store_err)?),
            dec: std::sync::Mutex::new(zstd::bulk::Decompressor::with_dictionary(dict).map_err(store_err)?),
        })
    }
}

/// An event's MessagePack, as its row stores it.
fn encode(codec: Option<&Codec>, mut plain: Vec<u8>) -> Vec<u8> {
    if let Some(c) = codec && let Ok(mut z) = c.enc.lock() {
        let mut out = vec![0; zstd::zstd_safe::compress_bound(plain.len()) + 1];
        if let Ok(n) = z.compress_to_buffer(&plain, &mut out[1..]) {
            out[0] = ZSTD;
            out.truncate(n + 1);
            return out;
        }
    }
    plain.insert(0, RAW);
    plain
}

/// An event row's MessagePack.
fn decode(codec: Option<&Codec>, row: &[u8]) -> Option<Vec<u8>> {
    match row.split_first()? {
        (&RAW, rest) => Some(rest.to_vec()),
        (&ZSTD, rest) => {
            let c = codec?;
            let mut d = c.dec.lock().ok()?;
            // Our one-shot compressor records the original size. Repetitive messages
            // can shrink by orders of magnitude, so no fixed ratio bounds it.
            let size = zstd::zstd_safe::get_frame_content_size(rest).ok()??;
            d.decompress(rest, usize::try_from(size).ok()?).ok()
        }
        _ => None,
    }
}

fn event_of(codec: Option<&Codec>, row: &[u8]) -> Option<EvRecord> {
    unpack(&decode(codec, row)?).ok()
}

fn store_err(e: impl std::fmt::Display) -> Error {
    Error::Store(e.to_string())
}

const SCHEMA: &str = "
CREATE TABLE IF NOT EXISTS meta (k TEXT PRIMARY KEY, v BLOB NOT NULL) WITHOUT ROWID;
CREATE TABLE IF NOT EXISTS rooms (id TEXT PRIMARY KEY, n INTEGER NOT NULL UNIQUE, v BLOB) WITHOUT ROWID;
CREATE TABLE IF NOT EXISTS events (
    n INTEGER PRIMARY KEY, room INTEGER NOT NULL, seq INTEGER NOT NULL, h INTEGER NOT NULL, utd TEXT,
    body TEXT, sender TEXT, ts INTEGER, emotes TEXT, v BLOB NOT NULL
);
CREATE UNIQUE INDEX IF NOT EXISTS events_at ON events (room, seq);
CREATE INDEX IF NOT EXISTS events_h ON events (h);
CREATE INDEX IF NOT EXISTS events_utd ON events (utd) WHERE utd IS NOT NULL;
DROP INDEX IF EXISTS events_said;
CREATE INDEX IF NOT EXISTS events_by_room ON events (room, n) WHERE body IS NOT NULL;
CREATE TABLE IF NOT EXISTS media (k TEXT PRIMARY KEY, v BLOB NOT NULL) WITHOUT ROWID;
CREATE TABLE IF NOT EXISTS message_links (
    room INTEGER NOT NULL, target TEXT NOT NULL, seq INTEGER NOT NULL, PRIMARY KEY (room, target, seq)
) WITHOUT ROWID;
CREATE VIRTUAL TABLE IF NOT EXISTS texts_fts USING fts5(
    body, content = 'events', content_rowid = 'n', tokenize = 'trigram remove_diacritics 1'
);
CREATE TRIGGER IF NOT EXISTS events_ai AFTER INSERT ON events WHEN new.body IS NOT NULL BEGIN
    INSERT INTO texts_fts (rowid, body) VALUES (new.n, new.body);
END;
CREATE TRIGGER IF NOT EXISTS events_ad AFTER DELETE ON events WHEN old.body IS NOT NULL BEGIN
    INSERT INTO texts_fts (texts_fts, rowid, body) VALUES ('delete', old.n, old.body);
END;
CREATE TRIGGER IF NOT EXISTS events_au AFTER UPDATE OF body ON events BEGIN
    INSERT INTO texts_fts (texts_fts, rowid, body) SELECT 'delete', old.n, old.body WHERE old.body IS NOT NULL;
    INSERT INTO texts_fts (rowid, body) SELECT new.n, new.body WHERE new.body IS NOT NULL;
END;
";

/// How rooms' histories are laid out (`timeline::chunks`). A store laid out otherwise has its
/// rooms and events read in again from the server: sessions, keys and media stay. 3: stores
/// from before sent messages were placed where the server has them (they could sit after
/// newer ones).
const LAYOUT: i64 = 3;

/// Lays a store out as `LAYOUT` says, if it isn't: what's in it of rooms and their events goes,
/// and sync starts over (keeping its place in to-device messages, which the server sends once).
fn lay_out(c: &mut Connection) -> rusqlite::Result<()> {
    let layout: Option<i64> = c.query_row("SELECT v FROM meta WHERE k = 'layout'", [], |r| r.get::<_, Vec<u8>>(0)).optional()?.and_then(|v| unpack(&v).ok());
    if layout == Some(LAYOUT) {
        return Ok(());
    }
    let tx = c.transaction()?;
    tx.execute("DELETE FROM events", [])?;
    tx.execute("DELETE FROM message_links", [])?;
    tx.execute("DROP TABLE IF EXISTS edits", [])?;
    tx.execute("DELETE FROM rooms", [])?;
    tx.execute("INSERT INTO texts_fts (texts_fts) VALUES ('rebuild')", [])?;
    let sync: Option<Vec<u8>> = tx.query_row("SELECT v FROM meta WHERE k = 'sync'", [], |r| r.get(0)).optional()?;
    if let Some(pos) = sync.and_then(|v| unpack::<crate::client::SyncPos>(&v).ok()) {
        let fresh = crate::client::SyncPos { to_device_since: pos.to_device_since, ..Default::default() };
        tx.execute("INSERT OR REPLACE INTO meta (k, v) VALUES ('sync', ?1)", [rmp_serde::to_vec_named(&fresh).map_err(|e| rusqlite::Error::ToSqlConversionFailure(Box::new(e)))?])?;
    }
    tx.execute("INSERT OR REPLACE INTO meta (k, v) VALUES ('layout', ?1)", [rmp_serde::to_vec_named(&LAYOUT).map_err(|e| rusqlite::Error::ToSqlConversionFailure(Box::new(e)))?])?;
    tx.commit()
}

/// An event id, as the store finds it: the first 64 bits of its SHA-256.
pub fn hash(id: &str) -> i64 {
    use sha2::Digest;
    let d = sha2::Sha256::digest(id.as_bytes());
    i64::from_le_bytes(d[..8].try_into().expect("8 bytes"))
}

/// An event's row number: when it was sent (ms), and some of its id's hash to tell apart those
/// sent the same millisecond.
fn order_key(ts: u64, h: i64) -> i64 {
    ((ts.min(1 << 52) as i64) << 10) | (h & 0x3ff)
}

/// Chats with fewer messages than this are searched by reading their messages newest first, which
/// stops at a page; bigger ones through the index.
const SCAN_UP_TO: i64 = 20_000;

/// A room's number, made the first time it's needed.
fn room_n(tx: &Connection, id: &str) -> rusqlite::Result<i64> {
    if let Some(n) = tx.prepare_cached("SELECT n FROM rooms WHERE id = ?1")?.query_row([id], |r| r.get(0)).optional()? {
        return Ok(n);
    }
    tx.prepare_cached("INSERT INTO rooms (id, n, v) VALUES (?1, (SELECT coalesce(max(n), 0) + 1 FROM rooms), NULL)")?.execute([id])?;
    tx.prepare_cached("SELECT n FROM rooms WHERE id = ?1")?.query_row([id], |r| r.get(0))
}

fn room_n_of(c: &Connection, id: &str) -> rusqlite::Result<Option<i64>> {
    c.prepare_cached("SELECT n FROM rooms WHERE id = ?1")?.query_row([id], |r| r.get(0)).optional()
}


/// A value as stored: MessagePack, by field name.
pub fn pack<T: Serialize>(value: &T) -> Result<Vec<u8>> {
    rmp_serde::to_vec_named(value).map_err(store_err)
}

pub fn unpack<T: DeserializeOwned>(bytes: &[u8]) -> Result<T> {
    rmp_serde::from_slice(bytes).map_err(store_err)
}

/// One search hit, as stored.
pub struct Hit {
    pub cursor: i64,
    pub id: String,
    pub room: String,
    pub sender: String,
    pub ts: u64,
    pub body: String,
    pub emotes: Option<String>,
}

impl Store {
    pub async fn open(prefix: &str, key: &[u8; 32]) -> Result<Store> {
        let name = rt::db_name(prefix);
        let db = rt::db_open(&name, key).await.map_err(store_err)?;
        rt::db_call(&db, |c| {
            // What search compares: lower case, accents aside (as the index tokenizes).
            c.create_scalar_function("fold", 1, rusqlite::functions::FunctionFlags::SQLITE_UTF8 | rusqlite::functions::FunctionFlags::SQLITE_DETERMINISTIC, |ctx| {
                Ok(crate::search::fold(&ctx.get::<String>(0)?))
            })?;
            c.execute_batch(SCHEMA)?;
            lay_out(c)
        })
        .await
        .map_err(|e| {
            if e.contains("not a database") { Error::Store("The store's key doesn't open it".into()) } else { store_err(e) }
        })?;
        let dict: Option<Vec<u8>> = rt::db_call(&db, |c| c.query_row("SELECT v FROM meta WHERE k = 'zdict'", [], |r| r.get(0)).optional()).await.map_err(store_err)?;
        let codec = std::sync::Arc::new(std::sync::RwLock::new(dict.map(|d| Codec::new(&d).map(std::sync::Arc::new)).transpose()?));
        let store = Store { db, name, codec };
        let codec = store.codec();
        store.call(move |c| upgrade_edits(c, codec.as_deref())).await?;
        Ok(store)
    }

    pub fn close(&self) {
        rt::db_close(&self.db);
    }

    fn codec(&self) -> Option<std::sync::Arc<Codec>> {
        self.codec.read().ok().and_then(|c| c.clone())
    }

    async fn call<T: Send + 'static>(&self, f: impl FnOnce(&mut Connection) -> rusqlite::Result<T> + Send + 'static) -> Result<T> {
        rt::db_call(&self.db, f).await.map_err(store_err)
    }

    async fn blob(&self, sql: &'static str, key: String) -> Result<Option<Vec<u8>>> {
        self.call(move |c| c.prepare_cached(sql)?.query_row([key], |r| r.get(0)).optional()).await
    }

    pub async fn meta<T: DeserializeOwned>(&self, key: &str) -> Result<Option<T>> {
        self.blob("SELECT v FROM meta WHERE k = ?1", key.to_owned()).await?.map(|b| unpack(&b)).transpose()
    }

    /// One room's record.
    pub async fn room(&self, id: &str) -> Result<Option<RoomRecord>> {
        self.blob("SELECT v FROM rooms WHERE id = ?1 AND v IS NOT NULL", id.to_owned()).await?.map(|b| unpack(&b)).transpose()
    }

    pub async fn rooms(&self) -> Result<Vec<RoomRecord>> {
        let all: Vec<Vec<u8>> = self.call(|c| c.prepare_cached("SELECT v FROM rooms WHERE v IS NOT NULL")?.query_map([], |r| r.get(0))?.collect()).await?;
        let mut out = Vec::with_capacity(all.len());
        for v in all {
            match unpack::<RoomRecord>(&v) {
                Ok(r) => out.push(r),
                Err(e) => rt::warn(&format!("[store] a room record doesn't read: {e}")),
            }
        }
        Ok(out)
    }

    /// Up to `count` of a room's events before `before` (exclusive), oldest first.
    pub async fn events_before(&self, room: &str, before: i64, count: u32) -> Result<Vec<EvRecord>> {
        let room = room.to_owned();
        let codec = self.codec();
        self.call(move |c| {
            let Some(n) = room_n_of(c, &room)? else { return Ok(vec![]) };
            let rows: Vec<Vec<u8>> = c.prepare_cached("SELECT v FROM events WHERE room = ?1 AND seq < ?2 ORDER BY seq DESC LIMIT ?3")?.query_map(params![n, before, count], |r| r.get(0))?.collect::<rusqlite::Result<_>>()?;
            Ok(rows.iter().rev().filter_map(|v| event_of(codec.as_deref(), v)).collect())
        })
        .await
    }

    /// Where these events are in a room's history, those of them it has: id → seq.
    pub async fn positions(&self, room: &str, ids: Vec<String>) -> Result<std::collections::HashMap<String, i64>> {
        let room = room.to_owned();
        let codec = self.codec();
        self.call(move |c| {
            let mut out = std::collections::HashMap::new();
            let Some(n) = room_n_of(c, &room)? else { return Ok(out) };
            let mut st = c.prepare_cached("SELECT seq, v FROM events WHERE h = ?1 AND room = ?2")?;
            for id in ids {
                let rows: Vec<(i64, Vec<u8>)> = st.query_map(params![hash(&id), n], |r| Ok((r.get(0)?, r.get(1)?)))?.collect::<rusqlite::Result<_>>()?;
                // The hash finds it; its id says it's the one.
                let found = match rows.len() {
                    0 => None,
                    1 => Some(rows[0].0),
                    _ => rows.into_iter().find(|(_, v)| event_of(codec.as_deref(), v).and_then(|e| crate::sync::event_id_of(&e.raw)).as_deref() == Some(id.as_str())).map(|(s, _)| s),
                };
                if let Some(seq) = found {
                    out.insert(id, seq);
                }
            }
            Ok(out)
        })
        .await
    }

    /// Edits can be much newer than the small window around a search hit.
    pub async fn message_edits(&self, room: &str, targets: Vec<String>) -> Result<Vec<Event>> {
        let codec = self.codec();
        let room = room.to_owned();
        self.call(move |c| {
            let Some(n) = room_n_of(c, &room)? else { return Ok(vec![]) };
            let mut edits = Vec::new();
            for id in targets {
                edits.extend(linked(c, codec.as_deref(), n, &id)?.into_iter().filter(|e| !e.redacted && crate::timeline::is_edit(e)));
            }
            Ok(edits)
        }).await
    }

    /// Events by id, in whichever rooms they are: (room, event).
    pub async fn events_by_id(&self, ids: Vec<String>) -> Result<Vec<(String, EvRecord)>> {
        let codec = self.codec();
        self.call(move |c| {
            let mut st = c.prepare_cached("SELECT r.id, e.v FROM events e JOIN rooms r ON r.n = e.room WHERE e.h = ?1")?;
            let mut out = Vec::with_capacity(ids.len());
            for id in ids {
                let rows: Vec<(String, Vec<u8>)> = st.query_map([hash(&id)], |r| Ok((r.get(0)?, r.get(1)?)))?.collect::<rusqlite::Result<_>>()?;
                // The hash finds it; its id says it's the one.
                if let Some((room, ev)) = rows.into_iter().filter_map(|(room, v)| Some((room, event_of(codec.as_deref(), &v)?))).find(|(_, e)| crate::sync::event_id_of(&e.raw).as_deref() == Some(id.as_str())) {
                    out.push((room, ev));
                }
            }
            Ok(out)
        })
        .await
    }

    /// Every stored event that waits for one of these Megolm sessions: (room, event).
    pub async fn waiting_for(&self, sessions: Vec<String>) -> Result<Vec<(String, EvRecord)>> {
        let codec = self.codec();
        self.call(move |c| {
            let mut st = c.prepare_cached("SELECT r.id, e.v FROM events e JOIN rooms r ON r.n = e.room WHERE e.utd = ?1")?;
            let mut out = Vec::new();
            for s in sessions {
                for row in st.query_map([s], |r| Ok((r.get::<_, String>(0)?, r.get::<_, Vec<u8>>(1)?)))? {
                    let (room, v) = row?;
                    if let Some(ev) = event_of(codec.as_deref(), &v) {
                        out.push((room, ev));
                    }
                }
            }
            Ok(out)
        })
        .await
    }

    /// Every Megolm session some stored event waits for: (room, session).
    pub async fn missing_sessions(&self) -> Result<Vec<(String, String)>> {
        self.call(|c| c.prepare_cached("SELECT DISTINCT r.id, e.utd FROM events e JOIN rooms r ON r.n = e.room WHERE e.utd IS NOT NULL")?.query_map([], |r| Ok((r.get(0)?, r.get(1)?)))?.collect()).await
    }

    /// All searches page by the same unique, time-ordered row number. Room and sender
    /// restrictions apply before LIMIT, even if a whole page would have been filtered out.
    pub async fn search(&self, words: Vec<String>, rooms: Option<Vec<String>>, ignored: std::collections::BTreeSet<String>, before: Option<i64>, limit: u32) -> Result<Vec<Hit>> {
        let codec = self.codec();
        self.call(move |c| {
            let mut args: Vec<rusqlite::types::Value> = Vec::new();
            let mut cond: Vec<String> = vec!["e.body IS NOT NULL".into()];
            let mut scan = false;
            match rooms.as_deref() {
                Some([]) => return Ok(vec![]),
                Some([room]) => {
                    let Some(n) = room_n_of(c, room)? else { return Ok(vec![]) };
                    cond.push("e.room = ?".into());
                    args.push(n.into());
                    // Bound the size check even for rooms with millions of messages.
                    scan = !c.prepare_cached("SELECT 1 FROM events WHERE room = ? AND body IS NOT NULL LIMIT 1 OFFSET ?")?.exists([n, SCAN_UP_TO])?;
                }
                Some(ids) => {
                    cond.push("e.room IN (SELECT n FROM rooms WHERE id IN (SELECT value FROM json_each(?)))".into());
                    args.push(serde_json::json!(ids).to_string().into());
                }
                None => {}
            }
            if !ignored.is_empty() {
                cond.push("e.sender NOT IN (SELECT value FROM json_each(?))".into());
                args.push(serde_json::json!(ignored).to_string().into());
            }
            // Three characters make a trigram: shorter words can't use the index, and are matched
            // in the text itself, among what the longer ones found.
            let (long, short): (Vec<&String>, Vec<&String>) = words.iter().partition(|w| !scan && w.chars().count() >= 3);
            let mut sql = String::from("SELECT r.id, e.sender, e.ts, e.body, e.emotes, e.v, e.n FROM ");
            if long.is_empty() {
                sql.push_str("events e JOIN rooms r ON r.n = e.room");
            } else {
                sql.push_str("texts_fts f JOIN events e ON e.n = f.rowid JOIN rooms r ON r.n = e.room");
                let q = long.iter().map(|w| format!("\"{}\"", w.replace('"', "\"\""))).collect::<Vec<_>>().join(" AND ");
                cond.push("texts_fts MATCH ?".into());
                args.push(q.into());
            }
            for w in &short {
                cond.push("instr(fold(e.body), ?) > 0".into());
                args.push((*w).clone().into());
            }
            // Name the FTS row directly so SQLite streams matches without sorting them.
            let by = if long.is_empty() { "e.n" } else { "f.rowid" };
            if let Some(b) = before {
                cond.push(format!("{by} < ?"));
                args.push(b.into());
            }
            sql.push_str(" WHERE ");
            sql.push_str(&cond.join(" AND "));
            sql.push_str(&format!(" ORDER BY {by} DESC LIMIT ?"));
            args.push((limit as i64).into());
            let mut st = c.prepare_cached(&sql)?;
            let rows = st.query_map(rusqlite::params_from_iter(args), |r| {
                Ok((r.get::<_, String>(0)?, r.get::<_, String>(1)?, r.get::<_, i64>(2)?, r.get::<_, String>(3)?, r.get::<_, Option<String>>(4)?, r.get::<_, Vec<u8>>(5)?, r.get::<_, i64>(6)?))
            })?;
            let mut out = Vec::new();
            for row in rows {
                let (room, sender, ts, body, emotes, v, cursor) = row?;
                // Its id, from the event itself (only the hits are read).
                let Some(id) = event_of(codec.as_deref(), &v).and_then(|e| crate::sync::event_id_of(&e.raw)) else { continue };
                out.push(Hit { cursor, id, room, sender, ts: ts as u64, body, emotes });
            }
            Ok(out)
        })
        .await
    }

    /// Compression's background work, a step at a time: trains the dictionary once enough events
    /// are stored, then compresses with it, a page of rows per call, those stored before it.
    /// Answers whether there's more to do.
    pub async fn compact(&self) -> Result<bool> {
        if self.codec().is_none() {
            let dict = self.call(|c| {
                if !c.prepare_cached("SELECT 1 FROM events LIMIT 1 OFFSET ?1")?.exists([TRAIN_AT - 1])? {
                    return Ok(None);
                }
                // A bounded sample, even for multi-megabyte events. On native the
                // database thread can train without blocking the engine. In the
                // browser use raw dictionary content, avoiding a synchronous
                // training pass and its large permanent wasm heap high-water mark.
                let mut rows = c.prepare("SELECT substr(v, 2, 1024) FROM events ORDER BY n DESC LIMIT ?1")?;
                let mut samples = Vec::new();
                let mut bytes = 0;
                for row in rows.query_map([SAMPLES], |r| r.get::<_, Vec<u8>>(0))? {
                    let sample = row?;
                    bytes += sample.len();
                    samples.push(sample);
                    if bytes >= if cfg!(target_arch = "wasm32") { DICT_BYTES } else { 1024 * 1024 } { break }
                }
                #[cfg(not(target_arch = "wasm32"))]
                let dict = zstd::dict::from_samples(&samples, DICT_BYTES).map_err(|e| rusqlite::Error::ToSqlConversionFailure(Box::new(e)))?;
                #[cfg(target_arch = "wasm32")]
                let dict = samples.concat();
                Ok(Some(dict))
            }).await?;
            let Some(dict) = dict else { return Ok(false) };
            let stored = dict.clone();
            self.call(move |c| c.execute("INSERT OR REPLACE INTO meta (k, v) VALUES ('zdict', ?1)", [stored])).await?;
            if let Ok(mut c) = self.codec.write() {
                *c = Some(std::sync::Arc::new(Codec::new(&dict)?));
            }
            return Ok(true);
        }
        let codec = self.codec();
        self.call(move |c| {
            let done: bool = c.query_row("SELECT 1 FROM meta WHERE k = 'zdone'", [], |_| Ok(true)).optional()?.unwrap_or(false);
            if done {
                return Ok(false);
            }
            let after: i64 = c.query_row("SELECT v FROM meta WHERE k = 'zat'", [], |r| r.get::<_, Vec<u8>>(0)).optional()?.and_then(|v| unpack(&v).ok()).unwrap_or(0);
            let rows: Vec<(i64, Vec<u8>)> = c.prepare_cached("SELECT n, v FROM events WHERE n > ?1 ORDER BY n LIMIT 256")?.query_map([after], |r| Ok((r.get(0)?, r.get(1)?)))?.collect::<rusqlite::Result<_>>()?;
            let tx = c.transaction()?;
            for (n, v) in &rows {
                if v.first() == Some(&RAW) {
                    tx.prepare_cached("UPDATE events SET v = ?2 WHERE n = ?1")?.execute(params![n, encode(codec.as_deref(), v[1..].to_vec())])?;
                }
            }
            match rows.last() {
                Some((n, _)) => tx.execute("INSERT OR REPLACE INTO meta (k, v) VALUES ('zat', ?1)", [pack(n).unwrap_or_default()])?,
                None => tx.execute("INSERT OR REPLACE INTO meta (k, v) VALUES ('zdone', x'')", [])?,
            };
            tx.commit()?;
            if rows.is_empty() {
                // Rows shrunk in place leave their pages half empty: packed again, once. The
                // dictionary is trained early (TRAIN_AT), so the store is small and this is quick.
                c.execute_batch("VACUUM; PRAGMA wal_checkpoint(TRUNCATE);")?;
            }
            Ok(!rows.is_empty())
        })
        .await
    }

    pub async fn media(&self, key: &str) -> Result<Option<Vec<u8>>> {
        self.blob("SELECT v FROM media WHERE k = ?1", key.to_owned()).await
    }

    pub async fn commit(&self, batch: Batch, durable: bool) -> Result<()> {
        if batch.writes.is_empty() {
            return Ok(());
        }
        let codec = self.codec();
        self.call(move |c| {
            if durable {
                c.execute_batch("PRAGMA synchronous = FULL")?;
            }
            let tx = c.transaction()?;
            for w in batch.writes {
                apply(&tx, w, codec.as_deref())?;
            }
            tx.commit()?;
            if durable {
                c.execute_batch("PRAGMA synchronous = NORMAL")?;
            }
            Ok(())
        })
        .await
    }
}

fn apply(tx: &Transaction, w: Write, codec: Option<&Codec>) -> rusqlite::Result<()> {
    match w {
        Write::Meta(k, v) => tx.prepare_cached("INSERT OR REPLACE INTO meta (k, v) VALUES (?1, ?2)")?.execute(params![k, v])?,
        Write::DelMeta(k) => tx.prepare_cached("DELETE FROM meta WHERE k = ?1")?.execute([k])?,
        Write::Room(id, v) => {
            let n = room_n(tx, &id)?;
            tx.prepare_cached("UPDATE rooms SET v = ?2 WHERE n = ?1")?.execute(params![n, v])?
        }
        Write::DelRoom(id) => {
            clear_events(tx, &id)?;
            tx.prepare_cached("DELETE FROM rooms WHERE id = ?1")?.execute([&id])?
        }
        Write::Event { room, seq, id, ts: sent, utd, v, text } => {
            let n = room_n(tx, &room)?;
            let h = hash(&id);
            let (body, sender, ts, emotes) = match &text {
                Some(Text::Put { body, sender, ts, emotes }) => (Some(body), Some(sender), Some(*ts as i64), emotes.as_ref()),
                _ => (None, None, None, None),
            };
            let at: Option<i64> = tx.prepare_cached("SELECT n FROM events WHERE room = ?1 AND seq = ?2")?.query_row(params![n, seq], |r| r.get(0)).optional()?;
            match at {
                Some(row) => tx
                    .prepare_cached("UPDATE events SET h = ?2, utd = ?3, body = ?4, sender = ?5, ts = ?6, emotes = ?7, v = ?8 WHERE n = ?1")?
                    .execute(params![row, h, utd, body, sender, ts, emotes, encode(codec, v)])?,
                None => {
                    // Numbered by when it was sent: the index reads matches newest first, and
                    // stops at a page.
                    let mut key = order_key(sent, h);
                    while tx.prepare_cached("SELECT 1 FROM events WHERE n = ?1")?.exists([key])? {
                        key += 1;
                    }
                    tx.prepare_cached("INSERT INTO events (n, room, seq, h, utd, body, sender, ts, emotes, v) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10)")?
                        .execute(params![key, n, seq, h, utd, body, sender, ts, emotes, encode(codec, v)])?
                }
            };
            // History may have brought the edit or redaction before its target.
            refresh_message(tx, codec, n, &id)?;
            if let Some(Text::Relation { target }) = text {
                link(tx, codec, n, &target, seq)?;
            }
            1
        }
        Write::DelEvent(room, seq) => tx.prepare_cached("DELETE FROM events WHERE room = (SELECT n FROM rooms WHERE id = ?1) AND seq = ?2")?.execute(params![room, seq])?,
        Write::ClearEvents(room) => clear_events(tx, &room)?,
        Write::Media(k, v) => tx.prepare_cached("INSERT OR REPLACE INTO media (k, v) VALUES (?1, ?2)")?.execute(params![k, v.as_slice()])?,
        Write::DelMedia(k) => tx.prepare_cached("DELETE FROM media WHERE k = ?1")?.execute([k])?,
    };
    Ok(())
}

fn clear_events(tx: &Transaction, room: &str) -> rusqlite::Result<usize> {
    tx.prepare_cached("DELETE FROM message_links WHERE room = (SELECT n FROM rooms WHERE id = ?1)")?.execute([room])?;
    tx.prepare_cached("DELETE FROM events WHERE room = (SELECT n FROM rooms WHERE id = ?1)")?.execute([room])
}

fn link(tx: &Transaction, codec: Option<&Codec>, room: i64, target: &str, seq: i64) -> rusqlite::Result<()> {
    tx.prepare_cached("INSERT OR IGNORE INTO message_links (room, target, seq) VALUES (?1, ?2, ?3)")?.execute(params![room, target, seq])?;
    refresh_message(tx, codec, room, target)
}

fn linked(c: &Connection, codec: Option<&Codec>, room: i64, id: &str) -> rusqlite::Result<Vec<Event>> {
    let mut links = c.prepare_cached("SELECT e.v FROM message_links l JOIN events e ON e.room = l.room AND e.seq = l.seq WHERE l.room = ?1 AND l.target = ?2 ORDER BY l.seq")?;
    let mut related = Vec::new();
    for v in links.query_map(params![room, id], |r| r.get::<_, Vec<u8>>(0))? {
        // Keep redacted edits here: removing the only edit restores the original.
        if let Some(ev) = event_of(codec, &v?).and_then(Event::parse) {
            related.push(ev);
        }
    }
    Ok(related)
}

/// The same replacement events as the timeline, including its sender and ordering rules.
/// A redaction changes the stored event itself, even outside the loaded room tail.
fn refresh_message(tx: &Transaction, codec: Option<&Codec>, room: i64, id: &str) -> rusqlite::Result<()> {
    let related: Vec<_> = linked(tx, codec, room, id)?.into_iter().map(Rc::new).collect();
    if related.is_empty() {
        return Ok(());
    }
    let row = tx.prepare_cached("SELECT n, v FROM events WHERE room = ?1 AND h = ?2")?
        .query_row(params![room, hash(id)], |r| Ok((r.get::<_, i64>(0)?, r.get::<_, Vec<u8>>(1)?))).optional()?;
    let Some((key, v)) = row else { return Ok(()) };
    let Some(ev) = event_of(codec, &v).and_then(Event::parse).filter(|e| e.event_id == id && !e.redacted) else { return Ok(()) };
    if let Some(redaction) = related.iter().find(|e| e.kind == "m.room.redaction" && !e.redacted) {
        let mut rec = ev.rec.clone();
        rec.redacted_by = Some(redaction.event_id.clone());
        rec.clear = None;
        rec.utd = None;
        let data = rmp_serde::to_vec_named(&rec).map_err(|e| rusqlite::Error::ToSqlConversionFailure(Box::new(e)))?;
        tx.prepare_cached("UPDATE events SET body = NULL, sender = NULL, ts = NULL, emotes = NULL, utd = NULL, v = ?2 WHERE n = ?1")?
            .execute(params![key, encode(codec, data)])?;
        if let Some(("m.replace", original)) = ev.relates_to() {
            refresh_message(tx, codec, room, original)?;
        }
    } else if !crate::timeline::is_edit(&ev) {
        let ev = Rc::new(ev);
        let edits = crate::timeline::aggregate(std::slice::from_ref(&ev), &related);
        let content = edits.get(id).and_then(|a| a.edit.as_ref()).unwrap_or(&ev.content);
        let (body, emotes) = crate::search::indexed(&ev.kind, content).map_or((None, None), |(b, e)| (Some(b), e));
        tx.prepare_cached("UPDATE events SET body = ?2, emotes = ?3, sender = ?4, ts = ?5 WHERE n = ?1")?
            .execute(params![key, body, emotes, ev.sender, ev.ts as i64])?;
    }
    Ok(())
}

/// Old stores kept only the last replacement's timestamp and body. The event row number
/// includes that timestamp, so inspect just that millisecond for each legacy edit.
fn upgrade_edits(c: &mut Connection, codec: Option<&Codec>) -> rusqlite::Result<()> {
    if !c.prepare("SELECT 1 FROM sqlite_schema WHERE name = 'edits'")?.exists([])? {
        return Ok(());
    }
    let tx = c.transaction()?;
    {
        let mut stmt = tx.prepare("SELECT old.target, e.room, e.seq, e.v FROM edits old CROSS JOIN events e WHERE e.n BETWEEN (old.ts << 10) AND (old.ts << 10) + 1023")?;
        let mut rows = stmt.query([])?;
        while let Some(row) = rows.next()? {
            let Some(mut rec) = event_of(codec, &row.get::<_, Vec<u8>>(3)?) else { continue };
            // Find what a later-redacted edit used to point to. The normal lookup
            // reads its redacted copy, so the old text cannot become searchable.
            rec.redacted_by = None;
            if let Some(ev) = Event::parse(rec)
                && let Some(("m.replace", target)) = ev.relates_to()
                && hash(target) == row.get::<_, i64>(0)?
            {
                link(&tx, codec, row.get(1)?, target, row.get(2)?)?;
            }
        }
    }
    tx.execute("DROP TABLE edits", [])?;
    tx.commit()
}

/// Writes collected to commit as one.
#[derive(Default)]
pub struct Batch {
    writes: Vec<Write>,
}

impl Batch {
    pub fn is_empty(&self) -> bool {
        self.writes.is_empty()
    }
    pub fn meta<T: Serialize>(&mut self, key: &str, value: &T) -> Result<()> {
        self.writes.push(Write::Meta(key.to_owned(), pack(value)?));
        Ok(())
    }
    pub fn del_meta(&mut self, key: &str) {
        self.writes.push(Write::DelMeta(key.to_owned()));
    }
    pub fn room(&mut self, room: &RoomRecord) -> Result<()> {
        self.writes.push(Write::Room(room.id.clone(), pack(room)?));
        Ok(())
    }
    pub fn del_room(&mut self, room: &str) {
        self.writes.push(Write::DelRoom(room.to_owned()));
    }
    /// An event, and what it adds to (or takes from) the search index.
    #[cfg(test)]
    pub fn event(&mut self, room: &str, ev: &EvRecord) -> Result<()> {
        let parsed = Event::parse(ev.clone()).ok_or_else(|| Error::invalid("Invalid event"))?;
        self.parsed_event(room, &parsed)
    }
    pub fn parsed_event(&mut self, room: &str, parsed: &Event) -> Result<()> {
        let ev = &parsed.rec;
        let id = parsed.event_id.clone();
        let ts = parsed.ts;
        let utd = ev.utd.as_ref().and_then(|u| u.session_id.clone());
        let text = crate::search::text_of(ev, parsed);
        self.writes.push(Write::Event { room: room.to_owned(), seq: ev.seq, id, ts, utd, v: pack(ev)?, text });
        Ok(())
    }
    pub fn del_event(&mut self, room: &str, seq: i64) {
        self.writes.push(Write::DelEvent(room.to_owned(), seq));
    }
    pub fn clear_events(&mut self, room: &str) {
        self.writes.push(Write::ClearEvents(room.to_owned()));
    }
    pub fn del_media(&mut self, key: &str) {
        self.writes.push(Write::DelMedia(key.to_owned()));
    }
    pub fn media(&mut self, key: &str, bytes: std::sync::Arc<Vec<u8>>) -> Result<()> {
        self.writes.push(Write::Media(key.to_owned(), bytes));
        Ok(())
    }
}

#[test]
fn compressed_messages_round_trip_even_when_highly_repetitive() {
    let codec = Codec::new(b"hello").unwrap();
    let text = "test ".repeat(8_000).into_bytes();
    let stored = encode(Some(&codec), text.clone());
    assert_eq!(stored[0], ZSTD);
    assert_eq!(decode(Some(&codec), &stored), Some(text));
}

#[cfg(all(test, not(target_arch = "wasm32")))]
#[test]
fn search_pages_do_not_skip_messages_sent_in_the_same_millisecond() {
    tokio::runtime::Builder::new_current_thread().build().unwrap().block_on(async {
        let dir = std::env::temp_dir().join(format!("chat-search-{}", std::process::id()));
        let store = Store::open(dir.to_str().unwrap(), &[0; 32]).await.unwrap();
        let mut batch = Batch::default();
        for seq in 0..101 {
            let raw = serde_json::json!({
                "event_id": format!("${seq}"), "type": "m.room.message", "sender": "@a:x",
                "origin_server_ts": 1796989200000_u64, "content": { "msgtype": "m.text", "body": "okay" }
            }).to_string();
            batch.event("!a:x", &EvRecord { seq, raw, clear: None, shield: None, utd: None, txn: None, redacted_by: None }).unwrap();
        }
        store.commit(batch, false).await.unwrap();
        for scope in [None, Some(vec!["!a:x".to_owned()]), Some(vec!["!a:x".to_owned(), "!b:x".to_owned()])] {
            for term in ["ok", "okay"] {
                let mut rows = store.search(vec![term.into()], scope.clone(), Default::default(), None, 100).await.unwrap();
                assert_eq!(rows.len(), 100);
                let cursor = rows.last().unwrap().cursor;
                rows.extend(store.search(vec![term.into()], scope.clone(), Default::default(), Some(cursor), 100).await.unwrap());
                assert_eq!(rows.len(), 101);
                assert_eq!(rows.iter().map(|h| &h.id).collect::<std::collections::HashSet<_>>().len(), 101);
            }
        }
        assert!(store.search(vec!["okay".into()], None, ["@a:x".into()].into(), None, 100).await.unwrap().is_empty());
        assert!(store.search(vec!["okay".into()], Some(vec![]), Default::default(), None, 100).await.unwrap().is_empty());
        store.close();
        std::fs::remove_dir_all(dir).unwrap();
    });
}
