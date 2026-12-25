//! Brings over what the app before this one kept (version 2, until December 2026): one SQLite
//! file of its own, with an index of its own. The encryption keys aren't in it: they are in
//! matrix-sdk's crypto store, which both versions open where it is.
//!
//! 1. When the store first opens, everything small comes over in one transaction: the session and
//!    its tokens, the place in sync, account data, the queue of sends, every room's record, and a
//!    list (`import`) of what's still to come. From then on this store is the one that counts.
//! 2. The app then copies the attachments waiting to be sent, and each room's events a page at a
//!    time, the list saying in the same transaction how far each has come. A room is opened,
//!    synced or read further back only once all of its events are here.
//! 3. Once nothing is left, the old file goes.
//!
//! Stopped anywhere, it goes on from there: the old file is only ever read, until it's deleted.
//! Delete this file, and the table, in a later version.

use std::sync::{Arc, Mutex};

use aza_store::rusqlite::{self, Connection, OptionalExtension, params};

use super::{Batch, Codec, DICT_BYTES, Store, event_of, pack, unpack, writer};
use crate::error::{Error, Result};
use crate::rt;

/// What the old store said of how its histories are laid out. One laid out otherwise is read in
/// again from the server, as the old app itself would have.
const LAYOUT: i64 = 3;
/// Small values the new store has as well. (`media_index` and what compression had come to aren't.)
const VALUES: &str = "'session', 'sync', 'account', 'profile', 'sends', 'send_files'";
const PAGE: i64 = 256;
const FILE: &str = "upload:";

struct Source {
    db: Connection,
    codec: Option<Codec>,
}

pub struct Old {
    source: Arc<Mutex<Option<Source>>>,
    prefix: String,
}

impl Old {
    /// Opens what an older app left, if it left anything, and brings over everything small.
    pub async fn open(prefix: &str, key: &[u8; 32], store: &aza_store::Store) -> Result<Old> {
        let mut old = Old { source: Arc::default(), prefix: prefix.to_owned() };
        let Some(db) = rt::old_store(prefix, key).await? else { return Ok(old) };
        let layout: Option<i64> = value(&db, "layout")?.and_then(|v| unpack(&v).ok());
        let codec = value(&db, "zdict")?.map(|d| Codec::new(&d)).transpose()?;
        old.source = Arc::new(Mutex::new(Some(Source { db, codec })));
        let source = old.source.clone();
        let begin = store.write_durable(move |tx| {
            let tx = tx.raw();
            if tx.prepare("SELECT 1 FROM meta WHERE k = 'old'")?.exists([])? {
                return Ok(());
            }
            let source = source.lock().map_err(stopped)?;
            let Some(Source { db, .. }) = &*source else { return Ok(()) };
            begin(db, tx, layout == Some(LAYOUT))?;
            Ok(())
        });
        begin.await?;
        Ok(old)
    }

    pub fn close(&self) {
        if let Ok(mut s) = self.source.lock() {
            s.take();
        }
    }
}

fn stopped<T>(_: T) -> aza_store::Error {
    aza_store::Error::App("an import stopped".into())
}

fn value(db: &Connection, key: &str) -> Result<Option<Vec<u8>>> {
    Ok(db.query_row("SELECT v FROM meta WHERE k = ?1", [key], |r| r.get(0)).optional().map_err(aza_store::Error::from)?)
}

/// Everything small, and the list of the rest. A row at a time: the notification extension may be
/// the first to run after an update, and has little memory.
fn begin(db: &Connection, tx: &Connection, whole: bool) -> rusqlite::Result<()> {
    let mut put = tx.prepare("INSERT OR REPLACE INTO meta (k, v) VALUES (?1, ?2)")?;
    let mut values = db.prepare(&format!("SELECT k, v FROM meta WHERE k IN ({VALUES})"))?;
    let mut rows = values.query([])?;
    while let Some(r) = rows.next()? {
        let (k, mut v): (String, Vec<u8>) = (r.get(0)?, r.get(1)?);
        // Its place in to-device messages stays: the server sends those once.
        if k == "sync" && !whole
            && let Ok(at) = unpack::<crate::client::SyncPos>(&v)
            && let Ok(fresh) = pack(&crate::client::SyncPos { to_device_since: at.to_device_since, ..Default::default() })
        {
            v = fresh;
        }
        put.execute(params![k, v])?;
    }
    let mut waits = tx.prepare("INSERT INTO import (k, below) VALUES (?1, ?2)")?;
    let mut files = db.prepare("SELECT k FROM media WHERE k >= 'upload:' AND k < 'upload;'")?;
    let mut rows = files.query([])?;
    while let Some(r) = rows.next()? {
        waits.execute(params![r.get::<_, String>(0)?, 0])?;
    }
    if whole {
        let mut rooms = db.prepare("SELECT id, n, v, EXISTS (SELECT 1 FROM events WHERE room = rooms.n) FROM rooms WHERE v IS NOT NULL")?;
        let mut room = tx.prepare("INSERT INTO rooms (id, n, v) VALUES (?1, ?2, ?3)")?;
        let mut rows = rooms.query([])?;
        while let Some(r) = rows.next()? {
            let id: String = r.get(0)?;
            room.execute(params![id, r.get::<_, i64>(1)?, r.get::<_, Vec<u8>>(2)?])?;
            if r.get(3)? {
                waits.execute(params![id, i64::MAX])?;
            }
        }
    }
    put.execute(params!["old", b""])?;
    Ok(())
}

/// The next page of a room's events, newest first. Answers whether there may be more.
fn page(from: &Source, tx: &Connection, room: &str, codec: Option<&Codec>) -> rusqlite::Result<bool> {
    let Some(below) = tx.prepare_cached("SELECT below FROM import WHERE k = ?1")?.query_row([room], |r| r.get::<_, i64>(0)).optional()? else { return Ok(false) };
    let mut events = from.db.prepare_cached("SELECT seq, v FROM events WHERE room = (SELECT n FROM rooms WHERE id = ?1) AND seq < ?2 ORDER BY seq DESC LIMIT ?3")?;
    let mut rows = events.query(params![room, below, PAGE])?;
    let mut batch = Batch::default();
    let (mut n, mut last) = (0, below);
    while let Some(r) = rows.next()? {
        (n, last) = (n + 1, r.get(0)?);
        let ev = event_of(from.codec.as_ref(), r.get_ref(1)?.as_blob()?).and_then(crate::model::Event::parse);
        match ev {
            Some(ev) => batch.parsed_event(room, &ev).map_err(|e| rusqlite::Error::ToSqlConversionFailure(Box::new(e)))?,
            None => aza_rt::warn!("an event of the old store doesn't read"),
        }
    }
    writer::write(tx, batch, codec)?;
    if n < PAGE {
        tx.prepare_cached("DELETE FROM import WHERE k = ?1")?.execute([room])?;
        return Ok(false);
    }
    tx.prepare_cached("UPDATE import SET below = ?2 WHERE k = ?1")?.execute(params![room, last])?;
    Ok(true)
}

impl Store {
    /// The rooms whose events aren't all here yet.
    pub async fn importing(&self) -> Result<Vec<String>> {
        self.call_after_writes(|c| c.prepare("SELECT k FROM import WHERE below <> 0")?.query_map([], |r| r.get(0))?.collect()).await
    }

    /// Attachments still to be sent come over first, each in a write of its own.
    pub async fn import_files(&self) -> Result<()> {
        let waiting: Vec<String> = self.call_after_writes(|c| c.prepare("SELECT k FROM import WHERE below = 0")?.query_map([], |r| r.get(0))?.collect()).await?;
        for k in waiting {
            debug_assert!(k.starts_with(FILE));
            let source = self.old.source.clone();
            let copy = self.db.write_durable(move |tx| {
                let source = source.lock().map_err(stopped)?;
                let from = source.as_ref().ok_or_else(|| stopped(()))?;
                if let Some(v) = from.db.query_row("SELECT v FROM media WHERE k = ?1", [&k], |r| r.get::<_, Vec<u8>>(0)).optional()? {
                    tx.run("INSERT OR IGNORE INTO files (k, v) VALUES (?1, ?2)", params![k, v])?;
                }
                tx.run("DELETE FROM import WHERE k = ?1", [&k])?;
                Ok(())
            });
            copy.await?;
        }
        Ok(())
    }

    /// Another page of a room's events. Answers whether there may be more.
    pub async fn import_page(&self, room: &str) -> Result<bool> {
        self.import_dictionary().await?;
        let (source, codec, room) = (self.old.source.clone(), self.codec(), room.to_owned());
        let more = self.db.write(move |tx| {
            let source = source.lock().map_err(stopped)?;
            let from = source.as_ref().ok_or_else(|| stopped(()))?;
            Ok(page(from, tx.raw(), &room, codec.as_deref())?)
        });
        Ok(more.await?)
    }

    /// The old store's dictionary was trained on these same events.
    async fn import_dictionary(&self) -> Result<()> {
        if self.codec().is_some() {
            return Ok(());
        }
        let source = self.old.source.clone();
        let found = self.db.write(move |tx| {
            let source = source.lock().map_err(stopped)?;
            let from = source.as_ref().ok_or_else(|| stopped(()))?;
            let dict: Option<Vec<u8>> = from.db.query_row("SELECT v FROM meta WHERE k = 'zdict'", [], |r| r.get(0)).optional()?;
            let Some(dict) = dict.filter(|d| d.len() <= DICT_BYTES * 2) else { return Ok(None) };
            // Nothing is stored yet that would have to be compressed again.
            if !tx.raw().prepare("SELECT 1 FROM events LIMIT 1")?.exists([])? {
                tx.run("INSERT OR REPLACE INTO meta (k, v) VALUES ('zdone', x'')", ())?;
            }
            tx.run("INSERT OR REPLACE INTO meta (k, v) VALUES ('zdict', ?1)", [&dict])?;
            Ok(Some(dict))
        });
        if let Some(dict) = found.await? {
            *self.codec.write().map_err(super::store_err)? = Some(Arc::new(Codec::new(&dict)?));
        }
        Ok(())
    }

    /// Everything is here: the old file goes. Answers whether there was one.
    pub async fn import_done(&self) -> Result<bool> {
        if self.old.source.lock().map_err(super::store_err)?.is_none() {
            return Ok(false);
        }
        let left: i64 = self.call_after_writes(|c| c.query_row("SELECT count(*) FROM import", [], |r| r.get(0))).await?;
        if left > 0 {
            return Err(Error::Store("The old store isn't all here yet".into()));
        }
        // On the disk itself before the only other copy goes.
        self.db.write_durable(|tx| tx.run("INSERT OR REPLACE INTO meta (k, v) VALUES ('old', x'01')", ())).await?;
        self.old.close();
        rt::delete_old_store(&self.old.prefix).await?;
        self.db.write(|tx| tx.run("DELETE FROM meta WHERE k = 'old'", ())).await?;
        Ok(true)
    }
}

#[cfg(all(test, not(target_arch = "wasm32")))]
mod tests {
    use super::*;
    use crate::model::{EvRecord, RoomRecord};
    use crate::timeline::chunks::Chunk;
    use serde_json::json;
    use std::path::PathBuf;

    const KEY: [u8; 32] = [7; 32];
    /// The old store's tables, as version 2 made them.
    const TABLES: &str = "
        CREATE TABLE meta (k TEXT PRIMARY KEY, v BLOB NOT NULL) WITHOUT ROWID;
        CREATE TABLE rooms (id TEXT PRIMARY KEY, n INTEGER NOT NULL UNIQUE, v BLOB) WITHOUT ROWID;
        CREATE TABLE events (n INTEGER PRIMARY KEY, room INTEGER NOT NULL, seq INTEGER NOT NULL, h INTEGER NOT NULL, utd TEXT,
            body TEXT, sender TEXT, ts INTEGER, emotes TEXT, v BLOB NOT NULL);
        CREATE UNIQUE INDEX events_at ON events (room, seq);
        CREATE TABLE media (k TEXT PRIMARY KEY, v BLOB NOT NULL) WITHOUT ROWID;";
    const ROOMS: i64 = 5;
    const EACH: i64 = 700;

    fn raw(room: i64, n: i64) -> EvRecord {
        let ts = 1_790_000_000_000_i64 + n * 40;
        let v = match n % 50 {
            // An edit of the message before, and the deletion of one before that.
            7 => json!({ "event_id": format!("$e{room}-{n}"), "sender": "@a:x", "origin_server_ts": ts, "type": "m.room.message",
                "content": { "msgtype": "m.text", "body": "* changed", "m.new_content": { "msgtype": "m.text", "body": format!("changed {n}") }, "m.relates_to": { "rel_type": "m.replace", "event_id": format!("$e{room}-{}", n - 1) } } }),
            8 => json!({ "event_id": format!("$e{room}-{n}"), "sender": "@a:x", "origin_server_ts": ts, "type": "m.room.redaction", "content": { "redacts": format!("$e{room}-{}", n - 4) } }),
            9 => json!({ "event_id": format!("$e{room}-{n}"), "sender": "@b:x", "origin_server_ts": ts, "type": "m.room.encrypted", "content": { "session_id": format!("s{room}") } }),
            _ => json!({ "event_id": format!("$e{room}-{n}"), "sender": "@a:x", "origin_server_ts": ts, "type": "m.room.message", "content": { "msgtype": "m.text", "body": format!("Message {n} of chat {room}") } }),
        };
        let utd = (n % 50 == 9).then(|| crate::model::Utd { session_id: Some(format!("s{room}")), cause: "Unable to decrypt".into() });
        EvRecord { seq: (1 << 32) + n, raw: v.to_string(), clear: None, shield: None, utd, txn: None, redacted_by: None }
    }

    fn old_store(name: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!("chat-old-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let c = Connection::open(dir.join("store.sqlite3")).unwrap();
        let hex: String = KEY.iter().map(|b| format!("{b:02x}")).collect();
        c.execute_batch(&format!("PRAGMA key = \"x'{hex}'\"; PRAGMA journal_mode = WAL; {TABLES}")).unwrap();
        let dict: Vec<u8> = (0..200).flat_map(|n| raw(1, n).raw.into_bytes()).take(DICT_BYTES).collect();
        let codec = Codec::new(&dict).unwrap();
        let meta = |k: &str, v: Vec<u8>| c.execute("INSERT INTO meta (k, v) VALUES (?1, ?2)", params![k, v]).unwrap();
        meta("layout", pack(&LAYOUT).unwrap());
        meta("session", pack(&json!({ "access_token": "one" })).unwrap());
        meta("sync", pack(&crate::client::SyncPos { pos: Some("p9".into()), to_device_since: Some("d4".into()), list_count: 5 }).unwrap());
        meta("sends", pack(&json!([{ "id": "txn:waiting" }])).unwrap());
        meta("zdict", dict);
        meta("media_index", pack(&json!([])).unwrap());
        c.execute("INSERT INTO media (k, v) VALUES ('upload:f', x'0102'), ('upload:f#thumb', x'03'), ('mxc://x/y|None', x'00')", []).unwrap();
        c.execute_batch("BEGIN").unwrap();
        for room in 1..=ROOMS {
            let rec = RoomRecord { id: format!("!{room}:x"), joined_count: 2, chunks: vec![Chunk { id: 1, lo: 1 << 32, hi: (1 << 32) + EACH, back: None }], ..Default::default() };
            c.execute("INSERT INTO rooms (id, n, v) VALUES (?1, ?2, ?3)", params![rec.id, room, pack(&rec).unwrap()]).unwrap();
            for n in 0..EACH {
                let ev = raw(room, n);
                // Some from before there was a dictionary.
                let v = super::super::encode((n > 90).then_some(&codec), pack(&ev).unwrap());
                c.execute("INSERT INTO events (n, room, seq, h, v) VALUES (?1, ?2, ?3, 0, ?4)", params![room * 10_000 + n, room, ev.seq, v]).unwrap();
            }
        }
        c.execute_batch("COMMIT").unwrap();
        dir
    }

    async fn whole(store: &Store) {
        assert_eq!(store.meta::<serde_json::Value>("session").await.unwrap().unwrap()["access_token"], "two");
        assert_eq!(store.meta::<crate::client::SyncPos>("sync").await.unwrap().unwrap().pos.as_deref(), Some("p9"));
        assert_eq!(store.meta::<serde_json::Value>("sends").await.unwrap().unwrap()[0]["id"], "txn:waiting");
        assert_eq!(store.file("upload:f").await.unwrap(), Some(vec![1, 2]));
        assert_eq!(store.file("upload:f#thumb").await.unwrap(), Some(vec![3]));
        assert_eq!(store.rooms().await.unwrap().len(), ROOMS as usize);
        for room in 1..=ROOMS {
            let id = format!("!{room}:x");
            let all = store.events_before(&id, i64::MAX, 10_000).await.unwrap();
            assert_eq!(all.len(), EACH as usize);
            for (n, ev) in all.iter().enumerate() {
                let was = raw(room, n as i64);
                assert_eq!(ev.seq, was.seq);
                // A deleted message is marked as such; everything else is as it was, to the byte.
                assert!(n % 50 == 4 || (ev.raw == was.raw && ev.redacted_by.is_none()), "{n}");
                assert_eq!(ev.redacted_by.is_some(), n % 50 == 4 && n + 4 < EACH as usize, "{n}");
            }
            let find = async |what: String| store.search(what, Some(vec![id.clone()]), Default::default(), None, 100, true).await.unwrap().into_iter().map(|h| h.id).collect::<Vec<_>>();
            assert_eq!(find("changed 207".into()).await, [format!("$e{room}-206")]);
            assert_eq!(find(format!("message 206 of chat {room}")).await, [""; 0], "the text before the edit");
            assert_eq!(find("message 204 of".into()).await, [""; 0], "a deleted message");
            assert_eq!(find("ESSAGE 203".into()).await, [format!("$e{room}-203")]);
        }
        assert_eq!(store.waiting_for(vec!["s3".into()]).await.unwrap().len(), (EACH / 50) as usize);
    }

    /// Goes through an update, stopping after every step it can stop after: each time the app
    /// closes, opens again and goes on. Every state of the files on the way is also opened as a
    /// crash would leave it: copied as it is, log and all, while the store is still open.
    #[test]
    fn an_update_stopped_anywhere_loses_nothing() {
        tokio::runtime::Builder::new_current_thread().enable_all().build().unwrap().block_on(async {
            let dir = old_store("stops");
            let mut crashes = 0;
            let copy = |n: usize| {
                let to = dir.with_extension(format!("crash{n}"));
                let _ = std::fs::remove_dir_all(&to);
                std::fs::create_dir_all(&to).unwrap();
                for f in std::fs::read_dir(&dir).unwrap().flatten() {
                    // The log's index is made again from the log.
                    if !f.file_name().to_string_lossy().ends_with("-shm") {
                        std::fs::copy(f.path(), to.join(f.file_name())).unwrap();
                    }
                }
                to
            };
            let finish = async |dir: &std::path::Path| {
                let store = Store::open(dir.to_str().unwrap(), &KEY).await.unwrap();
                // A crash at the very start leaves the old session; the app would have gone on with it.
                if store.meta::<serde_json::Value>("session").await.unwrap().unwrap()["access_token"] == "one" {
                    renew(&store).await;
                }
                store.import_files().await.unwrap();
                for r in store.importing().await.unwrap() {
                    while store.import_page(&r).await.unwrap() {}
                }
                store.import_done().await.unwrap();
                whole(&store).await;
                store.close();
                assert!(!dir.join("store.sqlite3").exists());
                let store = Store::open(dir.to_str().unwrap(), &KEY).await.unwrap();
                whole(&store).await;
                assert!(!store.import_done().await.unwrap());
                store.close();
            };
            async fn renew(store: &Store) {
                // The tokens are renewed here from now on: what the old store says of them is stale.
                let mut b = Batch::default();
                b.meta("session", &json!({ "access_token": "two" })).unwrap();
                store.commit(b, true).await.unwrap();
            }
            let mut steps = 0;
            loop {
                let store = Store::open(dir.to_str().unwrap(), &KEY).await.unwrap();
                if steps == 0 {
                    let c = copy(crashes);
                    crashes += 1;
                    finish(&c).await;
                    std::fs::remove_dir_all(c).unwrap();
                    renew(&store).await;
                }
                steps += 1;
                if steps == 2 {
                    store.import_files().await.unwrap();
                } else if steps > 2 {
                    // One page, of whichever chat someone opens.
                    let rooms = store.importing().await.unwrap();
                    let Some(r) = rooms.get(steps % rooms.len().max(1)) else {
                        assert!(store.import_done().await.unwrap());
                        store.close();
                        break;
                    };
                    store.import_page(r).await.unwrap();
                }
                let c = copy(crashes);
                crashes += 1;
                store.close();
                finish(&c).await;
                std::fs::remove_dir_all(c).unwrap();
            }
            assert!(crashes > 15, "{crashes}");
            finish_check(&dir).await;
            std::fs::remove_dir_all(dir).unwrap();
        });
    }

    async fn finish_check(dir: &std::path::Path) {
        assert!(!dir.join("store.sqlite3").exists());
        let store = Store::open(dir.to_str().unwrap(), &KEY).await.unwrap();
        whole(&store).await;
        store.close();
    }

    #[test]
    fn a_store_of_another_layout_keeps_the_session_and_reads_history_again() {
        tokio::runtime::Builder::new_current_thread().enable_all().build().unwrap().block_on(async {
            let dir = old_store("layout");
            let c = Connection::open(dir.join("store.sqlite3")).unwrap();
            let hex: String = KEY.iter().map(|b| format!("{b:02x}")).collect();
            c.execute_batch(&format!("PRAGMA key = \"x'{hex}'\"; DELETE FROM meta WHERE k = 'layout'")).unwrap();
            drop(c);
            let store = Store::open(dir.to_str().unwrap(), &KEY).await.unwrap();
            let at = store.meta::<crate::client::SyncPos>("sync").await.unwrap().unwrap();
            assert_eq!((at.pos, at.to_device_since.as_deref()), (None, Some("d4")));
            assert!(store.meta::<serde_json::Value>("session").await.unwrap().is_some());
            assert!(store.rooms().await.unwrap().is_empty() && store.importing().await.unwrap().is_empty());
            store.import_files().await.unwrap();
            assert!(store.import_done().await.unwrap());
            store.close();
            std::fs::remove_dir_all(dir).unwrap();
        });
    }

    #[test]
    #[ignore = "offline benchmark"]
    fn how_long_an_update_takes() {
        tokio::runtime::Builder::new_current_thread().enable_all().build().unwrap().block_on(async {
            for _ in 0..5 {
                let dir = old_store("time");
                let t = std::time::Instant::now();
                let store = Store::open(dir.to_str().unwrap(), &KEY).await.unwrap();
                let opened = t.elapsed();
                for r in store.importing().await.unwrap() {
                    while store.import_page(&r).await.unwrap() {}
                }
                println!("open {opened:?}, {} messages {:?}", ROOMS * EACH, t.elapsed() - opened);
                store.close();
                std::fs::remove_dir_all(dir).unwrap();
            }
        });
    }
}
