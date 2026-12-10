//! The account's own store: one SQLite database (SQLCipher: the whole file is encrypted, its
//! search index too), on OPFS in the browser and in the account's folder on iPhone.
//!
//! - `rooms`: each room's record, and a number its events go by (a room id is long; an event
//!   row says which room it's in with the number).
//! - `events`: every event of every room, by room and position; its id's 64-bit hash, to find
//!   it by; while it can't be read, the Megolm session it waits for; and for a message, what it
//!   says (`body`: an edit's text, if it was edited), who said it and when, for search.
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

use rusqlite::{Connection, OptionalExtension, Transaction, params};
use serde::Serialize;
use serde::de::DeserializeOwned;

use crate::error::{Error, Result};
use crate::model::{EvRecord, RoomRecord};
use crate::rt;

/// What a message adds to, or takes from, the search index.
#[derive(Clone, Debug)]
pub enum Text {
    /// A message's own text.
    Put { sender: String, ts: u64, body: String, emotes: Option<String> },
    /// An edit: its text replaces the message's, if it's newer than what replaced it before.
    Edit { target: String, ts: u64, body: String },
    /// Gone (redacted): nothing of it stays searchable.
    Remove { id: String },
}

enum Write {
    Meta(String, Vec<u8>),
    DelMeta(String),
    Room(String, Vec<u8>),
    DelRoom(String),
    Event { room: String, seq: i64, id: String, ts: u64, utd: Option<String>, v: Vec<u8>, text: Option<Text> },
    DelEvent(String, i64),
    ClearEvents(String),
    Media(String, Vec<u8>),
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
    enc: zstd::dict::EncoderDictionary<'static>,
    dec: zstd::dict::DecoderDictionary<'static>,
}

impl Codec {
    fn new(dict: &[u8]) -> Codec {
        Codec { enc: zstd::dict::EncoderDictionary::copy(dict, LEVEL), dec: zstd::dict::DecoderDictionary::copy(dict) }
    }
}

/// An event's MessagePack, as its row stores it.
fn encode(codec: Option<&Codec>, plain: Vec<u8>) -> Vec<u8> {
    if let Some(c) = codec
        && let Ok(mut z) = zstd::bulk::Compressor::with_prepared_dictionary(&c.enc)
        && let Ok(packed) = z.compress(&plain)
    {
        let mut out = Vec::with_capacity(packed.len() + 1);
        out.push(ZSTD);
        out.extend_from_slice(&packed);
        return out;
    }
    let mut out = Vec::with_capacity(plain.len() + 1);
    out.push(RAW);
    out.extend_from_slice(&plain);
    out
}

/// An event row's MessagePack.
fn decode(codec: Option<&Codec>, row: &[u8]) -> Option<Vec<u8>> {
    match row.split_first()? {
        (&RAW, rest) => Some(rest.to_vec()),
        (&ZSTD, rest) => {
            let c = codec?;
            let mut d = zstd::bulk::Decompressor::with_prepared_dictionary(&c.dec).ok()?;
            d.decompress(rest, 64 * rest.len() + 4096).ok()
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
CREATE INDEX IF NOT EXISTS events_said ON events (room, ts) WHERE body IS NOT NULL;
CREATE TABLE IF NOT EXISTS media (k TEXT PRIMARY KEY, v BLOB NOT NULL) WITHOUT ROWID;
CREATE TABLE IF NOT EXISTS edits (target INTEGER PRIMARY KEY, ts INTEGER NOT NULL, body TEXT NOT NULL);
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
    tx.execute("DELETE FROM edits", [])?;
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
        let codec = std::sync::Arc::new(std::sync::RwLock::new(dict.map(|d| std::sync::Arc::new(Codec::new(&d)))));
        Ok(Store { db, name, codec })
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

    /// Messages whose text has every one of `words` in it (each already folded), newest first:
    /// in one room, or all; older than `before` (ms), when paging on.
    pub async fn search(&self, words: Vec<String>, room: Option<String>, before: Option<u64>, limit: u32) -> Result<Vec<Hit>> {
        let codec = self.codec();
        self.call(move |c| {
            let room_n = match &room {
                Some(r) => match room_n_of(c, r)? {
                    Some(n) => Some(n),
                    None => return Ok(vec![]),
                },
                None => None,
            };
            // A chat of ordinary size: its messages, newest first, read until a page matches
            // (any part of a word, as the index matches). A big one, or every chat: the index,
            // whose matches come newest first (rows are numbered by time) and stop at a page.
            let scan = match room_n {
                Some(n) => c.prepare_cached("SELECT count(*) FROM events WHERE room = ?1 AND body IS NOT NULL")?.query_row([n], |r| r.get::<_, i64>(0))? <= SCAN_UP_TO,
                None => false,
            };
            // Three characters make a trigram: shorter words can't use the index, and are matched
            // in the text itself, among what the longer ones found.
            let (long, short): (Vec<&String>, Vec<&String>) = words.iter().partition(|w| !scan && w.chars().count() >= 3);
            let mut args: Vec<rusqlite::types::Value> = Vec::new();
            let mut cond: Vec<String> = vec!["e.body IS NOT NULL".into()];
            let mut sql = String::from("SELECT r.id, e.sender, e.ts, e.body, e.emotes, e.v FROM ");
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
            if let Some(n) = room_n {
                cond.push("e.room = ?".into());
                args.push(n.into());
            }
            // Newest first: a chat's by its (room, ts) index; otherwise by row number, which is time.
            let (by, key) = match (long.is_empty(), room_n.is_some()) {
                (true, true) => ("e.ts", None),
                (true, false) => ("e.n", Some(())),
                (false, _) => ("f.rowid", Some(())),
            };
            if let Some(b) = before {
                cond.push(format!("{by} < ?"));
                args.push(if key.is_some() { order_key(b, 0).into() } else { (b as i64).into() });
            }
            sql.push_str(" WHERE ");
            sql.push_str(&cond.join(" AND "));
            sql.push_str(&format!(" ORDER BY {by} DESC LIMIT ?"));
            args.push((limit as i64).into());
            let mut st = c.prepare_cached(&sql)?;
            let rows = st.query_map(rusqlite::params_from_iter(args), |r| {
                Ok((r.get::<_, String>(0)?, r.get::<_, String>(1)?, r.get::<_, i64>(2)?, r.get::<_, String>(3)?, r.get::<_, Option<String>>(4)?, r.get::<_, Vec<u8>>(5)?))
            })?;
            let mut out = Vec::new();
            for row in rows {
                let (room, sender, ts, body, emotes, v) = row?;
                // Its id, from the event itself (only the hits are read).
                let Some(id) = event_of(codec.as_deref(), &v).and_then(|e| crate::sync::event_id_of(&e.raw)) else { continue };
                out.push(Hit { id, room, sender, ts: ts as u64, body, emotes });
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
            let samples: Option<Vec<Vec<u8>>> = self
                .call(|c| {
                    let n: i64 = c.query_row("SELECT count(*) FROM events", [], |r| r.get(0))?;
                    if n < TRAIN_AT {
                        return Ok(None);
                    }
                    let rows: Vec<Vec<u8>> = c.prepare("SELECT v FROM events ORDER BY random() LIMIT ?1")?.query_map([SAMPLES], |r| r.get(0))?.collect::<rusqlite::Result<_>>()?;
                    Ok(Some(rows.iter().filter_map(|v| decode(None, v)).collect()))
                })
                .await?;
            let Some(samples) = samples else { return Ok(false) };
            let dict = zstd::dict::from_samples(&samples, DICT_BYTES).map_err(store_err)?;
            let stored = dict.clone();
            self.call(move |c| c.execute("INSERT OR REPLACE INTO meta (k, v) VALUES ('zdict', ?1)", [stored])).await?;
            if let Ok(mut c) = self.codec.write() {
                *c = Some(std::sync::Arc::new(Codec::new(&dict)));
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
            let rows: Vec<(i64, Vec<u8>)> = c.prepare_cached("SELECT n, v FROM events WHERE n > ?1 ORDER BY n LIMIT 1000")?.query_map([after], |r| Ok((r.get(0)?, r.get(1)?)))?.collect::<rusqlite::Result<_>>()?;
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
            // What it says, if it's a message (an edit that came first says it instead).
            let (body, sender, ts, emotes) = match &text {
                Some(Text::Put { body, sender, ts, emotes, .. }) => {
                    let edited: Option<String> = tx.prepare_cached("SELECT body FROM edits WHERE target = ?1")?.query_row([h], |r| r.get(0)).optional()?;
                    (Some(edited.unwrap_or_else(|| body.clone())), Some(sender.clone()), Some(*ts as i64), emotes.clone())
                }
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
            match text {
                Some(Text::Edit { target, ts, body }) => edit(tx, hash(&target), ts, &body)?,
                Some(Text::Remove { id }) => {
                    let h = hash(&id);
                    tx.prepare_cached("DELETE FROM edits WHERE target = ?1")?.execute([h])?;
                    tx.prepare_cached("UPDATE events SET body = NULL, sender = NULL, ts = NULL, emotes = NULL WHERE h = ?1 AND body IS NOT NULL")?.execute([h])?
                }
                _ => 0,
            }
        }
        Write::DelEvent(room, seq) => tx.prepare_cached("DELETE FROM events WHERE room = (SELECT n FROM rooms WHERE id = ?1) AND seq = ?2")?.execute(params![room, seq])?,
        Write::ClearEvents(room) => clear_events(tx, &room)?,
        Write::Media(k, v) => tx.prepare_cached("INSERT OR REPLACE INTO media (k, v) VALUES (?1, ?2)")?.execute(params![k, v])?,
        Write::DelMedia(k) => tx.prepare_cached("DELETE FROM media WHERE k = ?1")?.execute([k])?,
    };
    Ok(())
}

fn clear_events(tx: &Transaction, room: &str) -> rusqlite::Result<usize> {
    tx.prepare_cached("DELETE FROM events WHERE room = (SELECT n FROM rooms WHERE id = ?1)")?.execute([room])
}

/// An edit's text, for what it edits: kept if it's the newest, and searched instead of the
/// message's own once the message is stored (now, or when history reaches it).
fn edit(tx: &Transaction, target: i64, ts: u64, body: &str) -> rusqlite::Result<usize> {
    let newer = tx
        .prepare_cached("INSERT INTO edits (target, ts, body) VALUES (?1, ?2, ?3) ON CONFLICT (target) DO UPDATE SET ts = excluded.ts, body = excluded.body WHERE excluded.ts >= edits.ts")?
        .execute(params![target, ts as i64, body])?;
    if newer == 0 {
        return Ok(0);
    }
    tx.prepare_cached("UPDATE events SET body = ?2 WHERE h = ?1 AND body IS NOT NULL")?.execute(params![target, body])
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
    pub fn event(&mut self, room: &str, ev: &EvRecord) -> Result<()> {
        let parsed = crate::model::Event::parse(ev.clone());
        let id = parsed.as_ref().map(|e| e.event_id.clone()).unwrap_or_default();
        let ts = parsed.as_ref().map(|e| e.ts).unwrap_or(0);
        let utd = ev.utd.as_ref().and_then(|u| u.session_id.clone());
        let text = parsed.as_ref().and_then(|p| crate::search::text_of(ev, p));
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
    pub fn media(&mut self, key: &str, bytes: Vec<u8>) -> Result<()> {
        self.writes.push(Write::Media(key.to_owned(), bytes));
        Ok(())
    }
}
