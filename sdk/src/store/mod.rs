//! The account's own store: one SQLite file (aza-store over SQLCipher: the whole file is
//! encrypted, its search index too), in the account's folder on iPhone and in OPFS in a browser.
//! One thread writes and others read, so opening a chat never waits for history being stored.
//!
//! - `rooms`: each room's record, and a number its events go by (a room id is long; an event
//!   row says which room it's in with the number).
//! - `events`: every event of every room, by room and position; its id's 64-bit hash, to find
//!   it by; while it can't be read, the Megolm session it waits for; and for a message, what it
//!   says (`body`: an edit's text, if it was edited), who said it and when, for search. Its row
//!   number is when it was sent, so searches answer newest first and stop early.
//! - `message_links`: where the edits and redactions of a message are in its room.
//! - `words`: the search index over those bodies: any part of a word matches, in any script,
//!   accents and case aside. An edit's text replaces what it edits, even when it arrives first
//!   (history is read newest first); a redaction takes it out.
//! - `meta`: small values. `files`: attachments waiting to be sent.
//! - `import`: what's still to come from the store of the app before this one (`old`).
//! - Events are compressed (zstd) with a dictionary trained on the account's own, once there are
//!   enough of them: a few hundred bytes of JSON each, too small to compress on their own. Each
//!   row's first byte says how it's stored; those stored before the dictionary are compressed
//!   again in the background (`compact`).
//!
//! Pictures seen before are in a file of their own (`media`): they can be fetched again, and
//! storing them never holds up a message.
//!
//! A write is one transaction: a sync response's rooms, events, their text and the position it
//! moved to commit together or not at all.

use std::rc::Rc;

use aza_store::rusqlite::{self, Connection, OptionalExtension, params};
use aza_store::text::Index;
use aza_store::{Options, Schema};
use serde::Serialize;
use serde::de::DeserializeOwned;

use crate::error::{Error, Result};
use crate::model::{EvRecord, Event, RoomRecord};
use crate::rt;
use packs::Events;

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
    Event { room: String, seq: i64, id: String, ts: u64, utd: Option<String>, v: Vec<u8>, text: Option<Text>, about: Vec<(String, bool)> },
    DelEvent(String, i64),
    ClearEvents(String),
    File(String, crate::media::Blob),
    DelFile(String),
}

pub struct Store {
    db: aza_store::Store,
    media: aza_store::Store,
    old: old::Old,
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
/// Pages of the search index put together in one step.
const MEND: i64 = 64;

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

/// The search index over what messages say.
const WORDS: Index = Index { name: "words", table: "events", id: "n", columns: &["body"], scopes: &["room"], inside: true };

/// A step that has shipped can't change by a letter: a store that took it wouldn't open any more.
/// `the_steps_that_shipped_stay_as_they_were` keeps watch.
fn schema() -> Schema {
    Schema::Keep(vec![
        "CREATE TABLE meta (k TEXT PRIMARY KEY, v BLOB NOT NULL) STRICT, WITHOUT ROWID;
         CREATE TABLE rooms (id TEXT PRIMARY KEY, n INTEGER NOT NULL UNIQUE, v BLOB) STRICT, WITHOUT ROWID;
         CREATE TABLE events (
             n INTEGER PRIMARY KEY, room INTEGER NOT NULL, seq INTEGER NOT NULL, h INTEGER NOT NULL, utd TEXT,
             body TEXT, sender TEXT, ts INTEGER, emotes TEXT, v BLOB NOT NULL
         ) STRICT;
         CREATE UNIQUE INDEX events_at ON events (room, seq);
         CREATE INDEX events_h ON events (h);
         CREATE INDEX events_utd ON events (utd) WHERE utd IS NOT NULL;
         CREATE TABLE message_links (
             room INTEGER NOT NULL, target TEXT NOT NULL, seq INTEGER NOT NULL, PRIMARY KEY (room, target, seq)
         ) STRICT, WITHOUT ROWID;
         CREATE TABLE files (k TEXT PRIMARY KEY, v BLOB NOT NULL) STRICT;
         CREATE TABLE import (k TEXT PRIMARY KEY, below INTEGER NOT NULL) STRICT, WITHOUT ROWID;"
            .into(),
        WORDS.sql().into(),
        format!("{}\n{}\n{}\n{}", pages::SCHEMA, packs::SCHEMA, previews::SCHEMA, WORDS.sql_to_fill()).into(),
    ])
}

#[cfg(feature = "oracle")]
pub fn steps() -> Vec<String> {
    let Schema::Keep(all) = schema() else { return vec![] };
    all.iter().map(|s| s.to_string()).chain([MEDIA.to_owned()]).collect()
}

/// Pictures: any change to this starts them over. Which there are is apart from their bytes, so
/// noting that one was seen writes a line, not the picture.
const MEDIA: &str = "CREATE TABLE media (n INTEGER PRIMARY KEY, k TEXT NOT NULL UNIQUE, seen INTEGER NOT NULL, size INTEGER NOT NULL, mime TEXT) STRICT;
    CREATE INDEX media_seen ON media (seen, size);
    CREATE TABLE bytes (n INTEGER PRIMARY KEY, v BLOB NOT NULL) STRICT;
    CREATE TRIGGER media_gone AFTER DELETE ON media BEGIN DELETE FROM bytes WHERE n = old.n; END;";
/// All of them together, and the largest one kept.
const MEDIA_BYTES: i64 = 256 * 1024 * 1024;
pub const MEDIA_ITEM: usize = 16 * 1024 * 1024;

/// An event id, as the store finds it: the first 64 bits of its SHA-256.
pub fn hash(id: &str) -> i64 {
    use sha2::Digest;
    let d = sha2::Sha256::digest(id.as_bytes());
    i64::from_le_bytes(d[..8].try_into().expect("8 bytes"))
}

/// An event's row number: when it was sent, in eighths of a second. The nearest free one, when
/// something else was sent then (`writer`).
fn order_key(ts: u64) -> i64 {
    (ts.min(1 << 52) / 125) as i64
}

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
#[derive(Clone, Debug, PartialEq)]
pub struct Hit {
    pub cursor: i64,
    pub id: String,
    pub room: String,
    pub sender: String,
    pub ts: u64,
    pub body: String,
    pub emotes: Option<String>,
    /// Of a photo or a video: the picture to show it with.
    pub still: Option<String>,
}

impl Store {
    /// `live`: for the app, which goes on to bring over what an older app left; not for a quick
    /// look at one message.
    pub async fn open(prefix: &str, key: &[u8; 32]) -> Result<Store> {
        let (path, media) = rt::store_paths(prefix)?;
        let db = aza_store::Store::open(Options::new(path, schema()).key(*key).cache(16384, 4096));
        db.ready().await?;
        let media = aza_store::Store::open(Options::new(media, Schema::Cache(MEDIA.into())).key(*key).readers(1).cache(1024, 1024));
        let old = old::Old::open(prefix, key, &db).await?;
        let dict: Option<Vec<u8>> = db.read(|db| db.one("SELECT v FROM meta WHERE k = 'zdict'", (), |r| r.get(0))).await?;
        let codec = std::sync::Arc::new(std::sync::RwLock::new(dict.map(|d| Codec::new(&d).map(std::sync::Arc::new)).transpose()?));
        let store = Store { db, media, old, codec };
        store.index_form().await?;
        Ok(store)
    }

    /// Commits what waits and lets go of every file and lock.
    pub fn close(&self) {
        self.old.close();
        let (a, b) = (self.db.close(), self.media.close());
        #[cfg(not(target_arch = "wasm32"))]
        {
            let _ = (a.wait(), b.wait());
        }
        #[cfg(target_arch = "wasm32")]
        drop((a, b));
    }

    fn codec(&self) -> Option<std::sync::Arc<Codec>> {
        self.codec.read().ok().and_then(|c| c.clone())
    }

    /// Reads one moment of the store, beside whatever is being written.
    async fn call<T: rt::Job>(&self, f: impl FnOnce(&Connection) -> rusqlite::Result<T> + rt::Job) -> Result<T> {
        Ok(self.db.read(move |db| Ok(f(db.raw())?)).await?)
    }

    /// Reads after every write asked for so far.
    async fn call_after_writes<T: rt::Job>(&self, f: impl FnOnce(&Connection) -> rusqlite::Result<T> + rt::Job) -> Result<T> {
        Ok(self.db.write(move |tx| Ok(f(tx.raw())?)).await?)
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
                Err(e) => aza_rt::warn!("a room record doesn't read", why = aza_rt::kind(&e)),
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
            let events = Events::new(c, codec.as_deref());
            let mut rows: Vec<Option<EvRecord>> = c.prepare_cached("SELECT room, seq, v FROM events WHERE room = ?1 AND seq < ?2 ORDER BY seq DESC LIMIT ?3")?.query_map(params![n, before, count], |r| events.of(r, 0))?.collect::<rusqlite::Result<_>>()?;
            rows.reverse();
            Ok(rows.into_iter().flatten().collect())
        })
        .await
    }

    /// An indexed range scan in either direction, returned in display order.
    pub async fn history_range(&self, room: &str, lo: i64, hi: i64, forward: bool, count: u32) -> Result<Vec<EvRecord>> {
        let room = room.to_owned();
        let codec = self.codec();
        self.call(move |c| {
            let Some(n) = room_n_of(c, &room)? else { return Ok(vec![]) };
            let events = Events::new(c, codec.as_deref());
            let sql = if forward {
                "SELECT room, seq, v FROM events WHERE room = ?1 AND seq >= ?2 AND seq < ?3 ORDER BY seq LIMIT ?4"
            } else {
                "SELECT room, seq, v FROM events WHERE room = ?1 AND seq >= ?2 AND seq < ?3 ORDER BY seq DESC LIMIT ?4"
            };
            let mut rows = c.prepare_cached(sql)?.query_map(params![n, lo, hi, count], |r| events.of(r, 0))?
                .collect::<rusqlite::Result<Vec<_>>>()?;
            if !forward { rows.reverse(); }
            Ok(rows.into_iter().flatten().collect())
        }).await
    }

    /// Where these events are in a room's history, those of them it has: id → seq.
    pub async fn positions(&self, room: &str, ids: Vec<String>) -> Result<std::collections::HashMap<String, i64>> {
        let room = room.to_owned();
        let codec = self.codec();
        self.call(move |c| {
            let mut out = std::collections::HashMap::new();
            let Some(n) = room_n_of(c, &room)? else { return Ok(out) };
            let mut st = c.prepare_cached("SELECT room, seq, v FROM events WHERE h = ?1 AND room = ?2")?;
            let events = Events::new(c, codec.as_deref());
            for id in ids {
                let rows: Vec<i64> = st.query_map(params![hash(&id), n], |r| r.get(1))?.collect::<rusqlite::Result<_>>()?;
                // The hash finds it; its id says it's the one.
                let found = match rows.len() {
                    0 => None,
                    1 => Some(rows[0]),
                    _ => st.query_map(params![hash(&id), n], |r| Ok((r.get::<_, i64>(1)?, events.of(r, 0)?)))?.collect::<rusqlite::Result<Vec<_>>>()?.into_iter()
                        .find(|(_, e)| e.as_ref().and_then(|e| crate::sync::event_id_of(&e.raw)).as_deref() == Some(id.as_str())).map(|(s, _)| s),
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
            if !c.prepare_cached("SELECT 1 FROM message_links WHERE room=?1 LIMIT 1")?.exists([n])? { return Ok(vec![]) }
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
            let mut st = c.prepare_cached("SELECT r.id, e.room, e.seq, e.v FROM events e JOIN rooms r ON r.n = e.room WHERE e.h = ?1")?;
            let events = Events::new(c, codec.as_deref());
            let mut out = Vec::with_capacity(ids.len());
            for id in ids {
                let rows: Vec<(String, Option<EvRecord>)> = st.query_map([hash(&id)], |r| Ok((r.get(0)?, events.of(r, 1)?)))?.collect::<rusqlite::Result<_>>()?;
                // The hash finds it; its id says it's the one.
                if let Some((room, ev)) = rows.into_iter().filter_map(|(room, e)| Some((room, e?))).find(|(_, e)| crate::sync::event_id_of(&e.raw).as_deref() == Some(id.as_str())) {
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
        // A page of history may be on its way in: its messages wait for these keys as well.
        self.call_after_writes(move |c| {
            let mut st = c.prepare_cached("SELECT r.id, e.room, e.seq, e.v FROM events e JOIN rooms r ON r.n = e.room WHERE e.utd = ?1")?;
            let events = Events::new(c, codec.as_deref());
            let mut out = Vec::new();
            for s in sessions {
                for row in st.query_map([s], |r| Ok((r.get::<_, String>(0)?, events.of(r, 1)?)))? {
                    let (room, ev) = row?;
                    if let Some(ev) = ev {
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
    pub async fn search(&self, term: String, rooms: Option<Vec<String>>, ignored: std::collections::BTreeSet<String>, before: Option<i64>, limit: u32, settled: bool) -> Result<Vec<Hit>> {
        self.find(lookup::Request { term, rooms, ignored, before, limit, ..Default::default() }, settled).await
    }

    /// The same, also by who said it, when, and what it is.
    pub async fn find(&self, request: lookup::Request, settled: bool) -> Result<Vec<Hit>> {
        // What's on screen is found, though its write may still be on its way. Not while history
        // comes in: writes are many then, and it's asked again anyway.
        if request.before.is_none() && settled {
            self.db.write(|_| Ok(())).await?;
        }
        let codec = self.codec();
        self.call(move |c| request.run(c, codec.as_deref())).await
    }

    /// Compression's background work, a step at a time: trains the dictionary once enough events
    /// are stored, then compresses with it, a page of rows per call, those stored before it.
    /// Answers whether there's more to do.
    pub async fn compact(&self) -> Result<bool> {
        if self.codec().is_none() {
            let dict = self.call(|c| {
                // Rows by themselves are the newest: history comes in packs, which need no dictionary.
                if !c.prepare_cached("SELECT 1 FROM (SELECT v FROM events ORDER BY n DESC LIMIT ?1 * 2) WHERE v <> x'02' LIMIT 1 OFFSET ?1 - 1")?.exists([TRAIN_AT])? {
                    return Ok(None);
                }
                // A bounded sample, even for multi-megabyte events. On native the
                // database thread can train without blocking the engine. In the
                // browser use raw dictionary content, avoiding a synchronous
                // training pass and its large permanent wasm heap high-water mark.
                let mut rows = c.prepare("SELECT substr(v, 2, 1024) FROM events WHERE v <> x'02' ORDER BY n DESC LIMIT ?1")?;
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
            self.db.write(move |tx| tx.run("INSERT OR REPLACE INTO meta (k, v) VALUES ('zdict', ?1)", [stored])).await?;
            if let Ok(mut c) = self.codec.write() {
                *c = Some(std::sync::Arc::new(Codec::new(&dict)?));
            }
            return Ok(true);
        }
        let codec = self.codec();
        let more = self.db.write(move |tx| {
            let c = tx.raw();
            if c.prepare_cached("SELECT 1 FROM meta WHERE k = 'zdone'")?.exists([])? {
                return Ok(false);
            }
            let after: i64 = tx.one("SELECT v FROM meta WHERE k = 'zat'", (), |r| r.get::<_, Vec<u8>>(0))?.and_then(|v| unpack(&v).ok()).unwrap_or(0);
            let count = if cfg!(target_arch = "wasm32") { 32 } else { 256 };
            let rows: Vec<(i64, Vec<u8>)> = tx.query("SELECT n, v FROM events WHERE n > ?1 ORDER BY n LIMIT ?2", [after, count], |r| Ok((r.get(0)?, r.get(1)?)))?;
            for (n, v) in &rows {
                if v.first() == Some(&RAW) {
                    c.prepare_cached("UPDATE events SET v = ?2 WHERE n = ?1")?.execute(params![n, encode(codec.as_deref(), v[1..].to_vec())])?;
                }
            }
            match rows.last() {
                Some((n, _)) => tx.run("INSERT OR REPLACE INTO meta (k, v) VALUES ('zat', ?1)", [pack(n).unwrap_or_default()])?,
                None => tx.run("INSERT OR REPLACE INTO meta (k, v) VALUES ('zdone', x'')", ())?,
            };
            Ok(!rows.is_empty())
        });
        Ok(more.await?)
    }

    /// Puts together the pieces a search index was left in, a few pages at a time: until this version
    /// every message read back was a piece of its own once its chat had an edit in it. Once a store;
    /// answers whether there's more to do.
    pub async fn mend(&self) -> Result<bool> {
        self.mend_by(MEND).await
    }

    async fn mend_by(&self, pages: i64) -> Result<bool> {
        let more = self.db.write(move |tx| {
            let c = tx.raw();
            let at: Option<Vec<u8>> = tx.one("SELECT v FROM meta WHERE k = 'mended'", (), |r| r.get(0))?;
            if at.as_deref() == Some(b"done") {
                return Ok(false);
            }
            let before = c.total_changes();
            // The first step, asked with a negative number, gathers every piece.
            c.prepare_cached("INSERT INTO words (words, rank) VALUES ('merge', ?1)")?.execute([if at.is_none() { -pages } else { pages }])?;
            let done = c.total_changes() - before < 2;
            tx.run("INSERT OR REPLACE INTO meta (k, v) VALUES ('mended', ?1)", [if done { &b"done"[..] } else { &b"going"[..] }])?;
            Ok(!done)
        });
        Ok(more.await?)
    }

    /// How many events are here, and the bytes that they, their search index and small pictures take.
    pub async fn held(&self) -> Result<(i64, i64)> {
        self.call(|c| {
            let events = c.query_row("SELECT count(*) FROM events", [], |r| r.get(0))?;
            let bytes = c.query_row("SELECT page_count * page_size FROM pragma_page_count(), pragma_page_size()", [], |r| r.get(0))?;
            Ok((events, bytes))
        })
        .await
    }

    /// An attachment waiting to be sent.
    pub async fn file(&self, key: &str) -> Result<Option<Vec<u8>>> {
        self.blob("SELECT v FROM files WHERE k = ?1", key.to_owned()).await
    }

    /// A picture seen before, and its type.
    pub async fn media(&self, key: &str) -> Result<Option<(Vec<u8>, Option<String>)>> {
        let key = key.to_owned();
        let read = self.media.read(move |db| db.one("SELECT b.v, m.mime, m.n, m.seen < (SELECT max(seen) FROM media) - 64 FROM media m JOIN bytes b USING (n) WHERE m.k = ?1", [key], |r| Ok((r.get(0)?, r.get(1)?, r.get::<_, i64>(2)?, r.get::<_, bool>(3)?))));
        let Some((bytes, mime, n, stale)) = read.await? else { return Ok(None) };
        if stale {
            // Seen again: among the last to go.
            self.media.write_lazy(move |tx| tx.run("UPDATE media SET seen = (SELECT max(seen) FROM media) + 1 WHERE n = ?1", [n]).map(drop));
        }
        Ok(Some((bytes, mime)))
    }

    /// Keeps a picture; those longest unseen go once there's no room.
    pub async fn keep_media(&self, key: &str, bytes: crate::media::Blob, mime: Option<String>) -> Result<()> {
        let key = key.to_owned();
        let kept = self.media.write(move |tx| {
            tx.run("DELETE FROM media WHERE k = ?1", [&key])?;
            if bytes.len() > MEDIA_ITEM {
                return Ok(());
            }
            let n = tx.insert("INSERT INTO media (k, seen, size, mime) VALUES (?1, (SELECT coalesce(max(seen), 0) + 1 FROM media), ?2, ?3)", params![key, bytes.len() as i64, mime])?;
            tx.run("INSERT INTO bytes (n, v) VALUES (?1, ?2)", params![n, bytes.as_slice()])?;
            tx.run("DELETE FROM media WHERE seen <= (SELECT seen FROM (SELECT seen, sum(size) OVER (ORDER BY seen DESC) AS held FROM media) WHERE held > ?1 ORDER BY seen DESC LIMIT 1)", [MEDIA_BYTES])?;
            Ok(())
        });
        Ok(kept.await?)
    }

    pub async fn commit(&self, batch: Batch, durable: bool) -> Result<()> {
        if batch.writes.is_empty() {
            return Ok(());
        }
        let codec = self.codec();
        // A browser writes at once, in this worker. The new dictionary counts only after its first
        // compressed rows commit with it, so a failed write never changes how later rows are
        // encoded.
        #[cfg(target_arch = "wasm32")]
        if codec.is_none() && let Some((bytes, first)) = batch.initial_dictionary() {
            let next = first.clone();
            let write = move |tx: &aza_store::Tx<'_>| {
                let mut batch = batch;
                if !tx.raw().prepare_cached("SELECT 1 FROM events LIMIT 1")?.exists([])? {
                    // No older, uncompressed rows to revisit on this account.
                    batch.writes.push(Write::Meta("zdone".into(), vec![]));
                }
                batch.writes.push(Write::Meta("zdict".into(), bytes));
                Ok(writer::write(tx.raw(), batch, Some(&first))?)
            };
            if durable { self.db.write_durable(write).await? } else { self.db.write(write).await? };
            *self.codec.write().map_err(store_err)? = Some(next);
            return Ok(());
        }
        let write = move |tx: &aza_store::Tx<'_>| Ok(writer::write(tx.raw(), batch, codec.as_deref())?);
        Ok(if durable { self.db.write_durable(write).await? } else { self.db.write(write).await? })
    }
}

#[cfg(feature = "oracle")]
pub mod oracle;
mod lookup;
pub use lookup::{Is, Request};
pub mod pages;
mod old;
mod packs;
pub mod previews;
mod writer;

fn clear_events(tx: &Connection, room: &str) -> rusqlite::Result<usize> {
    pages::cleared(tx, room)?;
    tx.prepare_cached("DELETE FROM message_links WHERE room = (SELECT n FROM rooms WHERE id = ?1)")?.execute([room])?;
    tx.prepare_cached("DELETE FROM packs WHERE room = (SELECT n FROM rooms WHERE id = ?1)")?.execute([room])?;
    tx.prepare_cached("DELETE FROM events WHERE room = (SELECT n FROM rooms WHERE id = ?1)")?.execute([room])
}

fn linked(c: &Connection, codec: Option<&Codec>, room: i64, id: &str) -> rusqlite::Result<Vec<Event>> {
    let mut links = c.prepare_cached("SELECT e.room, e.seq, e.v FROM message_links l JOIN events e ON e.room = l.room AND e.seq = l.seq WHERE l.room = ?1 AND l.target = ?2 ORDER BY l.seq")?;
    let mut related = Vec::new();
    let events = Events::new(c, codec);
    for e in links.query_map(params![room, id], |r| events.of(r, 0))? {
        // Keep redacted edits here: removing the only edit restores the original.
        if let Some(ev) = e?.and_then(Event::parse) {
            related.push(ev);
        }
    }
    Ok(related)
}

/// The same replacement events as the timeline, including its sender and ordering rules.
/// A redaction changes the stored event itself, even outside the loaded room tail.
fn refresh_message(tx: &Connection, codec: Option<&Codec>, room: i64, id: &str) -> rusqlite::Result<()> {
    let related: Vec<_> = linked(tx, codec, room, id)?.into_iter().map(Rc::new).collect();
    if related.is_empty() {
        return Ok(());
    }
    let row = tx.prepare_cached("SELECT n, room, seq, v FROM events WHERE room = ?1 AND h = ?2")?
        .query_row(params![room, hash(id)], |r| Ok((r.get::<_, i64>(0)?, Events::new(tx, codec).of(r, 1)?))).optional()?;
    let Some((key, rec)) = row else { return Ok(()) };
    let Some(ev) = rec.and_then(Event::parse).filter(|e| e.event_id == id && !e.redacted) else { return Ok(()) };
    let ev = Rc::new(ev);
    match said(&ev, &related)? {
        Said::Gone(rec) => {
            tx.prepare_cached("UPDATE events SET body = NULL, sender = NULL, ts = NULL, emotes = NULL, utd = NULL, v = ?2 WHERE n = ?1")?
                .execute(params![key, encode(codec, rec)])?;
            pages::changed(tx, room, &ev)?;
            if let Some(("m.replace", original)) = ev.relates_to() {
                refresh_message(tx, codec, room, original)?;
            }
        }
        Said::Now(text) => {
            let (body, emotes) = text.map_or((None, None), |(b, e)| (Some(b), e));
            tx.prepare_cached("UPDATE events SET body = ?2, emotes = ?3, sender = ?4, ts = ?5 WHERE n = ?1")?
                .execute(params![key, body, emotes, ev.sender, ev.ts as i64])?;
        }
        Said::Itself => {}
    }
    Ok(())
}

/// What's left of an event with everything said about it.
enum Said {
    /// Redacted: its record as it's kept from now on.
    Gone(Vec<u8>),
    /// What it says now, to search in.
    Now(Option<(String, Option<String>)>),
    /// An edit, which isn't a message of its own.
    Itself,
}

fn said(ev: &Rc<Event>, related: &[Rc<Event>]) -> rusqlite::Result<Said> {
    if let Some(redaction) = related.iter().find(|e| e.kind == "m.room.redaction" && !e.redacted) {
        let mut rec = ev.rec.clone();
        rec.redacted_by = Some(redaction.event_id.clone());
        rec.clear = None;
        rec.utd = None;
        return Ok(Said::Gone(rmp_serde::to_vec_named(&rec).map_err(|e| rusqlite::Error::ToSqlConversionFailure(Box::new(e)))?));
    }
    if crate::timeline::is_edit(ev) {
        return Ok(Said::Itself);
    }
    let edits = crate::timeline::aggregate(std::slice::from_ref(ev), related);
    let content = edits.get(&ev.event_id).and_then(|a| a.edit.as_ref()).unwrap_or(&ev.content);
    Ok(Said::Now(crate::search::indexed(&ev.kind, content)))
}

/// Writes collected to commit as one.
#[derive(Default)]
pub struct Batch {
    writes: Vec<Write>,
}

impl Batch {
    // A browser can take the raw dictionary directly from a substantial
    // response, before inserting thousands of events only to rewrite them.
    // Smaller batches still use the incremental, disk-backed training path.
    #[cfg(any(target_arch = "wasm32", test))]
    fn initial_dictionary(&self) -> Option<(Vec<u8>, std::sync::Arc<Codec>)> {
        let mut sample = Vec::new();
        for op in &self.writes {
            let Write::Event { v, .. } = op else { continue };
            let n = v.len().min(1024).min(DICT_BYTES - sample.len());
            sample.extend_from_slice(&v[..n]);
            if sample.len() == DICT_BYTES { break }
        }
        if sample.len() < 16 * 1024 { return None; }
        let codec = Codec::new(&sample).ok()?;
        Some((sample, std::sync::Arc::new(codec)))
    }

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
        self.writes.push(Write::Event { room: room.to_owned(), seq: ev.seq, id, ts, utd, v: pack(ev)?, text, about: crate::timeline::about(parsed) });
        Ok(())
    }
    pub fn del_event(&mut self, room: &str, seq: i64) {
        self.writes.push(Write::DelEvent(room.to_owned(), seq));
    }
    pub fn clear_events(&mut self, room: &str) {
        self.writes.push(Write::ClearEvents(room.to_owned()));
    }
    pub fn del_file(&mut self, key: &str) {
        self.writes.push(Write::DelFile(key.to_owned()));
    }
    pub fn file(&mut self, key: &str, bytes: crate::media::Blob) {
        self.writes.push(Write::File(key.to_owned(), bytes));
    }
}

#[cfg(all(test, not(target_arch = "wasm32")))]
mod filling {
    use super::*;
    use serde_json::json;

    fn said(seq: i64) -> EvRecord {
        let content = match seq % 64 {
            // An edit of the one before: from the first of these on, the run used to be written backwards.
            63 => json!({ "msgtype": "m.text", "body": "* x", "m.new_content": { "msgtype": "m.text", "body": format!("edited {}", seq - 1) }, "m.relates_to": { "rel_type": "m.replace", "event_id": format!("${}", seq - 1) } }),
            _ => json!({ "msgtype": "m.text", "body": format!("number {seq} is here") }),
        };
        let raw = json!({ "event_id": format!("${seq}"), "type": "m.room.message", "sender": "@a:x", "origin_server_ts": 1_700_000_000_000_i64 + seq * 1000, "content": content }).to_string();
        EvRecord { seq, raw, clear: None, shield: None, utd: None, txn: None, redacted_by: None }
    }

    async fn page(s: &Store, seqs: std::ops::Range<i64>) {
        let mut b = Batch::default();
        seqs.rev().for_each(|n| b.event("!a:x", &said(n)).unwrap());
        s.commit(b, false).await.unwrap();
    }

    async fn pieces(s: &Store) -> i64 {
        s.db.read(|db| Ok(db.one("SELECT count(DISTINCT segid) FROM words_idx", (), |r| r.get(0))?.unwrap_or(0))).await.unwrap()
    }

    async fn right(s: &Store, count: i64) {
        s.db.write(|tx| tx.run("INSERT INTO words (words) VALUES ('integrity-check')", ())).await.unwrap();
        let found = |q: &str| s.search(q.into(), None, Default::default(), None, 100_000, true);
        let edited = found("edited").await.unwrap();
        assert_eq!(edited.len() as i64, count / 64);
        assert!(edited.is_sorted_by_key(|h| std::cmp::Reverse(h.ts)));
        assert_eq!(found("is here").await.unwrap().len() as i64, count - count / 64 * 2);
        assert_eq!(found("number 1000 is").await.unwrap().len(), 1);
    }

    fn run(name: &str, f: impl AsyncFnOnce(Store, String)) {
        let dir = std::env::temp_dir().join(format!("chat-fill-{name}-{}", std::process::id())).to_str().unwrap().to_owned();
        let _ = std::fs::remove_dir_all(&dir);
        tokio::runtime::Builder::new_current_thread().build().unwrap().block_on(async {
            f(Store::open(&dir, &[0; 32]).await.unwrap(), dir.clone()).await;
        });
        std::fs::remove_dir_all(dir).unwrap();
    }

    /// History comes newest first, and chats have edits: neither may leave the index in a piece a message.
    #[test]
    fn a_chat_with_edits_fills_the_index_in_few_pieces() {
        run("few", async |s, _| {
            for p in (0..32).rev() {
                page(&s, p * 256..p * 256 + 256).await;
            }
            let n = pieces(&s).await;
            assert!(n <= 16, "{n} pieces");
            right(&s, 8192).await;
            s.close();
        });
    }

    /// How long a store that was filled in pieces is mended for, and the longest anything waits for a step of it.
    #[test]
    #[ignore]
    fn mending() {
        run("mending", async |s, _| {
            let number = |name: &str, or: i64| std::env::var(name).ok().and_then(|n| n.parse().ok()).unwrap_or(or);
            let (count, by) = (number("MESSAGES", 1 << 17), number("PAGES", MEND));
            page(&s, count..count + 1).await;
            let words = "quick coffee yesterday near your place really good shall go again friday rain okay maybe later tonight then see you there".split(' ').collect::<Vec<_>>();
            for p in (0..count / 512).rev() {
                let words = words.clone();
                s.db.write(move |tx| {
                    for n in (p * 512..p * 512 + 512).rev() {
                        let body: Vec<_> = (0..8).map(|k| words[(n * 7 + k * k * 5) as usize % words.len()]).collect();
                        tx.raw().prepare_cached("INSERT INTO events (n, room, seq, h, body, sender, ts, v) VALUES (?1, 1, ?1, ?1 * 0x9E3779B1, ?2, '@a:x', ?1, x'00')")?.execute(params![n, body.join(" ")])?;
                        // As SQLite did for every row whose trigger wrote to the index.
                        tx.raw().prepare_cached("INSERT INTO words (words) VALUES ('flush')")?.execute([])?;
                    }
                    Ok(())
                }).await.unwrap();
            }
            let had = pieces(&s).await;
            let (all, mut worst, mut steps) = (std::time::Instant::now(), 0.0f64, 0);
            loop {
                let t = std::time::Instant::now();
                let more = s.mend_by(by).await.unwrap();
                worst = worst.max(t.elapsed().as_secs_f64() * 1e3);
                steps += 1;
                if !more { break }
            }
            println!("{count} rows, {had} pieces, {by} pages a step: {:.1} s in {steps} steps, the longest {worst:.0} ms, {} left", all.elapsed().as_secs_f64(), pieces(&s).await);
            s.close();
        });
    }

    /// Updated halfway through: what the version before left in pieces is right, the rest goes in
    /// whole, and the pieces are put together.
    #[test]
    fn a_fill_begun_by_the_version_before_ends_right_and_whole() {
        run("half", async |s, dir| {
            // As it was: each row by itself, backwards, its trigger putting its words in.
            for p in (16..32).rev() {
                for n in (p * 256..p * 256 + 256).rev() {
                    page(&s, n..n + 1).await;
                }
            }
            s.close();
            let s = Store::open(&dir, &[0; 32]).await.unwrap();
            for p in (0..16).rev() {
                page(&s, p * 256..p * 256 + 256).await;
            }
            right(&s, 8192).await;
            while s.mend().await.unwrap() {}
            assert!(!s.mend().await.unwrap());
            assert_eq!(pieces(&s).await, 1);
            right(&s, 8192).await;
            s.close();
        });
    }
}

/// Today's phones: what the version before this one left, opened by this one.
#[cfg(all(test, not(target_arch = "wasm32")))]
mod updating {
    use super::*;
    use serde_json::json;

    const KEY: [u8; 32] = [3; 32];
    const ROOM: &str = "!a:x";

    fn raw(seq: i64) -> String {
        let content = if seq % 32 == 0 {
            json!({ "msgtype": "m.image", "body": "a.jpg", "url": format!("mxc://x/{seq}"), "info": { "w": 1200, "h": 1600 } })
        } else {
            json!({ "msgtype": "m.text", "body": format!("number {seq} and some words that people say to each other") })
        };
        json!({ "event_id": format!("${seq}"), "type": "m.room.message", "sender": "@a:x", "origin_server_ts": 1_600_000_000_000_i64 + seq * 150_000, "content": content }).to_string()
    }

    /// The first two steps of the schema, each event in a row of its own, and what isn't sent yet.
    async fn before(dir: &str, count: i64) {
        let Schema::Keep(mut steps) = schema() else { unreachable!() };
        steps.truncate(2);
        let (path, _) = rt::store_paths(dir).unwrap();
        let db = aza_store::Store::open(Options::new(path, Schema::Keep(steps)).key(KEY).cache(16384, 4096));
        db.ready().await.unwrap();
        for from in (0..count).step_by(4096) {
            db.write(move |tx| {
                let c = tx.raw();
                c.execute("INSERT OR IGNORE INTO rooms (id, n, v) VALUES (?1, 1, x'00')", [ROOM])?;
                for seq in from..(from + 4096).min(count) {
                    let rec = EvRecord { seq, raw: raw(seq), clear: None, shield: None, utd: None, txn: None, redacted_by: None };
                    let (v, words) = (pack(&rec).unwrap(), (seq % 32 != 0).then(|| format!("number {seq} and some words that people say to each other")));
                    let ts = 1_600_000_000_000_i64 + seq * 150_000;
                    c.prepare_cached("INSERT INTO events (n, room, seq, h, body, sender, ts, v) VALUES (?1, 1, ?2, ?3, ?4, '@a:x', ?5, ?6)")?
                        .execute(params![order_key(ts as u64), seq, hash(&format!("${seq}")), words, ts, encode(None, v)])?;
                }
                Ok(())
            }).await.unwrap();
        }
        db.write(|tx| {
            tx.run("INSERT INTO files (k, v) VALUES ('a photo not sent', x'0102')", ())?;
            tx.run("INSERT INTO meta (k, v) VALUES ('a message not sent', x'03')", ())
        }).await.unwrap();
        db.close().wait().unwrap();
    }

    fn size(dir: &str) -> u64 {
        std::fs::read_dir(dir).unwrap().map(|e| e.unwrap().metadata().unwrap().len()).sum()
    }

    async fn all_there(s: &Store, count: i64) {
        let of = |sql: &'static str| s.db.read(move |db| Ok(db.one(sql, (), |r| r.get::<_, Vec<u8>>(0))?));
        assert_eq!(of("SELECT v FROM files WHERE k = 'a photo not sent'").await.unwrap(), Some(vec![1, 2]));
        assert_eq!(of("SELECT v FROM meta WHERE k = 'a message not sent'").await.unwrap(), Some(vec![3]));
        let events = s.events_before(ROOM, i64::MAX, count as u32 + 1).await.unwrap();
        assert_eq!(events.len() as i64, count);
        assert!(events.iter().enumerate().all(|(i, e)| e.seq == i as i64 && e.raw == raw(e.seq)));
        let found = s.search("number 77 and".into(), None, Default::default(), None, count as u32, true).await.unwrap();
        assert!(found.iter().any(|h| h.id == "$77"));
    }

    fn run(f: impl Future<Output = ()>) {
        tokio::runtime::Builder::new_current_thread().build().unwrap().block_on(f);
    }

    /// In a process of its own, which is killed: opens the store and makes pages until then.
    #[test]
    #[ignore]
    fn child() {
        let dir = std::env::var("STORE").unwrap();
        run(async {
            let s = Store::open(&dir, &KEY).await.unwrap();
            println!("open");
            while !s.index("@a:x", None, 8, true).await.unwrap().is_empty() {}
            println!("done");
        });
    }

    #[test]
    fn it_is_all_there_whenever_the_first_opening_is_killed() {
        use std::process::{Command, Stdio};
        let dir = std::env::temp_dir().join(format!("chat-killed-{}", std::process::id())).to_str().unwrap().to_owned();
        let _ = std::fs::remove_dir_all(&dir);
        run(before(&dir, 16384));
        for n in 0..24_u64 {
            let mut child = Command::new(std::env::current_exe().unwrap()).args(["updating::child", "--ignored", "--nocapture"]).env("STORE", &dir)
                .stdout(Stdio::null()).stderr(Stdio::null()).spawn().unwrap();
            std::thread::sleep(std::time::Duration::from_millis(4 + n * n));
            let _ = child.kill();
            child.wait().unwrap();
        }
        run(async {
            let s = Store::open(&dir, &KEY).await.unwrap();
            all_there(&s, 16384).await;
            while !s.index("@a:x", None, 8, true).await.unwrap().is_empty() {}
            let made = s.db.read(|db| Ok(db.one("SELECT count(*) FROM pages p JOIN page_rows r USING (room, at) WHERE p.fresh = 1", (), |r| r.get::<_, i64>(0))?)).await.unwrap();
            assert_eq!(made, Some(64));
            s.close();
        });
        std::fs::remove_dir_all(dir).unwrap();
    }

    /// How long the first opening takes, a page before any was made, and what it needs on the disk.
    #[test]
    #[ignore]
    fn first_opening() {
        let count: i64 = std::env::var("MESSAGES").ok().and_then(|n| n.parse().ok()).unwrap_or(1 << 18);
        let dir = std::env::temp_dir().join("chat-first-opening").to_str().unwrap().to_owned();
        let _ = std::fs::remove_dir_all(&dir);
        run(async {
            before(&dir, count).await;
            let had = size(&dir);
            let t = std::time::Instant::now();
            let s = Store::open(&dir, &KEY).await.unwrap();
            let opened = t.elapsed();
            let r = pages::Reader::new(&s, "@a:x");
            let t = std::time::Instant::now();
            r.table(ROOM.into(), i64::MAX, None, false).wait().unwrap();
            r.pages(ROOM.into(), vec![(count >> 8) / 2], false).wait().unwrap();
            println!("{count} events, {} MB: opened in {opened:.0?}, a page from the middle after {:.0?} more", had / 1_000_000, t.elapsed());
            let (t, mut most) = (std::time::Instant::now(), 0);
            while !s.index("@a:x", None, 8, true).await.unwrap().is_empty() { most = most.max(size(&dir)) }
            println!("all pages made in {:.1} s; at most {} MB on the way", t.elapsed().as_secs_f64(), most / 1_000_000);
            all_there(&s, count).await;
            s.close();
            println!("{} MB in the end", size(&dir) / 1_000_000);
        });
        std::fs::remove_dir_all(dir).unwrap();
    }
}

/// SHA-256 of each step a store out there has taken.
#[test]
fn the_steps_that_shipped_stay_as_they_were() {
    use sha2::Digest;
    const SHIPPED: [&str; 2] = ["60a57d04892c0dc59d30185f01b2ab8d9d9f5fca5bf97c86e4d2571a499660b6", "f92b58bca6e2c51e6455aa0b9790dd161215049cc317300f80055b4c0940b86d"];
    let Schema::Keep(steps) = schema() else { panic!() };
    for (step, was) in steps.iter().zip(SHIPPED) {
        let is: String = sha2::Sha256::digest(step.as_bytes()).iter().map(|b| format!("{b:02x}")).collect();
        assert_eq!(is, was);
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
        // Read back page by page, newest first, faster than eight a second: still in order.
        for page in (0..4).rev() {
            let mut batch = Batch::default();
            for seq in (page * 100..page * 100 + 100).rev() {
                let raw = serde_json::json!({
                    "event_id": format!("$b{seq}"), "type": "m.room.message", "sender": "@b:x",
                    "origin_server_ts": 1796999200000_u64 + seq as u64 * 20, "content": { "msgtype": "m.text", "body": "burst" }
                }).to_string();
                batch.event("!b:x", &EvRecord { seq, raw, clear: None, shield: None, utd: None, txn: None, redacted_by: None }).unwrap();
            }
            store.commit(batch, false).await.unwrap();
        }
        let burst = store.search("burst".into(), None, Default::default(), None, 1000, true).await.unwrap();
        assert_eq!(burst.len(), 400);
        assert!(burst.is_sorted_by_key(|h| std::cmp::Reverse(h.ts)));
        for scope in [None, Some(vec!["!a:x".to_owned()]), Some(vec!["!a:x".to_owned(), "!b:x".to_owned()])] {
            for term in ["o", "ok", "OKAY", "kay"] {
                let mut rows = store.search(term.into(), scope.clone(), Default::default(), None, 100, true).await.unwrap();
                assert_eq!(rows.len(), 100);
                let cursor = rows.last().unwrap().cursor;
                rows.extend(store.search(term.into(), scope.clone(), Default::default(), Some(cursor), 100, true).await.unwrap());
                assert_eq!(rows.len(), 101);
                assert_eq!(rows.iter().map(|h| &h.id).collect::<std::collections::HashSet<_>>().len(), 101);
            }
        }
        assert!(store.search("okay".into(), None, ["@a:x".into()].into(), None, 100, true).await.unwrap().is_empty());
        assert!(store.search("okay".into(), Some(vec![]), Default::default(), None, 100, true).await.unwrap().is_empty());
        store.close();
        std::fs::remove_dir_all(dir).unwrap();
    });
}

#[test]
fn a_search_keeps_to_who_when_and_what() {
    tokio::runtime::Builder::new_current_thread().build().unwrap().block_on(async {
        let dir = std::env::temp_dir().join(format!("chat-sift-{}", std::process::id()));
        let store = Store::open(dir.to_str().unwrap(), &[0; 32]).await.unwrap();
        const DAY: u64 = 86_400_000;
        let start = 20_000 * DAY;
        for room in ["!a:x", "!b:x"] {
            let mut batch = Batch::default();
            for seq in 0..700_i64 {
                let content = match seq % 7 {
                    0 => serde_json::json!({ "msgtype": "m.image", "body": format!("IMG_{seq}.jpg"), "url": "mxc://x/p", "info": { "w": 4, "h": 3 } }),
                    1 => serde_json::json!({ "msgtype": "m.file", "body": format!("plan {seq}.pdf"), "url": "mxc://x/f" }),
                    2 => serde_json::json!({ "msgtype": "m.text", "body": format!("see https://example.org/{seq}") }),
                    _ => serde_json::json!({ "msgtype": "m.text", "body": format!("hello {seq}") }),
                };
                let raw = serde_json::json!({
                    "event_id": format!("${seq}{room}"), "type": "m.room.message", "sender": if seq % 2 == 0 { "@a:x" } else { "@b:x" },
                    "origin_server_ts": start + seq as u64 * (DAY / 100), "content": content
                }).to_string();
                batch.event(room, &EvRecord { seq, raw, clear: None, shield: None, utd: None, txn: None, redacted_by: None }).unwrap();
            }
            store.commit(batch, false).await.unwrap();
        }
        let base = || Request { limit: 1000, ..Default::default() };
        let one = || Request { rooms: Some(vec!["!a:x".into()]), ..base() };
        // Pages made or not, the answer is the same.
        for made in [false, true] {
            if made {
                while !store.index("@a:x", None, 64, true).await.unwrap().is_empty() {}
            }
            let photos = store.find(Request { is: vec![Is::Photo], ..base() }, true).await.unwrap();
            assert_eq!(photos.len(), 200);
            assert!(photos.iter().all(|h| h.still.is_some()) && photos.is_sorted_by_key(|h| std::cmp::Reverse(h.cursor)));
            let first = store.find(Request { is: vec![Is::Photo], limit: 64, ..base() }, true).await.unwrap();
            assert_eq!(first[..], photos[..64]);
            let next = store.find(Request { is: vec![Is::Photo], limit: 64, before: Some(first[63].cursor), ..base() }, true).await.unwrap();
            assert_eq!(next[..], photos[64..128]);
            assert_eq!(store.find(Request { is: vec![Is::File], term: "plan 638".into(), ..one() }, true).await.unwrap().len(), 1);
            assert_eq!(store.find(Request { is: vec![Is::Link], ..one() }, true).await.unwrap().len(), 100);
            assert_eq!(store.find(Request { is: vec![Is::Link, Is::Photo], ..one() }, true).await.unwrap().len(), 200);
            assert!(store.find(Request { is: vec![Is::Voice], ..base() }, true).await.unwrap().is_empty());
        }
        let said = store.find(Request { sender: Some("@b:x".into()), ..one() }, true).await.unwrap();
        assert!(!said.is_empty() && said.iter().all(|h| h.sender == "@b:x" && h.room == "!a:x"));
        let day = store.find(Request { from: Some(start + DAY), to: Some(start + 2 * DAY), ..one() }, true).await.unwrap();
        assert!(!day.is_empty() && day.iter().all(|h| (start + DAY..start + 2 * DAY).contains(&h.ts)));
        assert!(store.find(Request { sender: Some("@b:x".into()), term: "hello".into(), ..base() }, true).await.unwrap().iter().all(|h| h.sender == "@b:x"));
        assert!(store.find(base(), true).await.unwrap().is_empty());
        store.close();
        std::fs::remove_dir_all(dir).unwrap();
    });
}

#[test]
fn first_batch_dictionary_is_bounded_and_reopens() {
    let mut b = Batch::default();
    assert!(b.initial_dictionary().is_none());
    for i in 0..150 {
        b.writes.push(Write::Event {
            room: "chat".into(), seq: i, id: format!("event-{i}"), ts: i as u64,
            about: vec![], utd: None, v: format!("example event {i} {}", "hello".repeat(400)).into_bytes(), text: None,
        });
    }
    let (sample, encoder) = b.initial_dictionary().unwrap();
    assert_eq!(sample.len(), DICT_BYTES);
    let bytes = b"example event 1 hello hello".to_vec();
    let row = encode(Some(&encoder), bytes.clone());
    assert_eq!(row[0], ZSTD);
    let reopened = Codec::new(&sample).unwrap();
    assert_eq!(decode(Some(&reopened), &row), Some(bytes));
}
