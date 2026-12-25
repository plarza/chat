//! Events as they came, a page of history compressed together. Alone, an event is a few hundred
//! bytes that say much the same as the one before it; together, 256 of them take a sixth of what
//! they do one by one, and are read in one go, as a page shows them.
//!
//! History that comes in bulk is packed as it's written. What changes afterwards (an edit's text,
//! a redaction, a message that can be read at last) is stored in its own row again, which counts.

use std::cell::RefCell;
use std::collections::HashMap;

use aza_store::rusqlite::{Connection, OptionalExtension, Result as Sql, Row, params};

use super::{Codec, decode, pages::page_of, unpack};
use crate::model::EvRecord;

/// An event row's bytes when they're in its page's pack.
pub const PACKED: &[u8] = &[2];

pub const SCHEMA: &str = "CREATE TABLE packs (room INTEGER NOT NULL, at INTEGER NOT NULL, v BLOB NOT NULL, PRIMARY KEY (room, at)) STRICT;";

/// Packs opened at once, in one look at the store.
const OPEN: usize = 8;
type Pack = HashMap<i64, Vec<u8>>;

/// Reads events from their rows, wherever their bytes are. For one look at the store: it doesn't
/// notice what's written meanwhile.
pub struct Events<'a> {
    c: &'a Connection,
    codec: Option<&'a Codec>,
    open: RefCell<Vec<((i64, i64), Pack)>>,
}

impl<'a> Events<'a> {
    pub fn new(c: &'a Connection, codec: Option<&'a Codec>) -> Events<'a> {
        Events { c, codec, open: RefCell::default() }
    }

    /// The event of a row that has its room, position and bytes in three columns, from `i` on.
    pub fn of(&self, r: &Row<'_>, i: usize) -> Sql<Option<EvRecord>> {
        let v = r.get_ref(i + 2)?.as_blob()?;
        if v != PACKED {
            return Ok(self.plain(v));
        }
        self.packed(r.get(i)?, r.get(i + 1)?)
    }

    fn plain(&self, v: &[u8]) -> Option<EvRecord> {
        unpack(&decode(self.codec, v)?).ok()
    }

    fn packed(&self, room: i64, seq: i64) -> Sql<Option<EvRecord>> {
        let key = (room, page_of(seq));
        let mut open = self.open.borrow_mut();
        let i = match open.iter().position(|(k, _)| *k == key) {
            Some(i) => i,
            None => {
                let v: Option<Vec<u8>> = self.c.prepare_cached("SELECT v FROM packs WHERE room = ?1 AND at = ?2")?.query_row(params![key.0, key.1], |r| r.get(0)).optional()?;
                let pack = v.and_then(|v| read(&v)).unwrap_or_default();
                if open.len() == OPEN {
                    open.remove(0);
                }
                open.push((key, pack));
                open.len() - 1
            }
        };
        Ok(open[i].1.get(&seq).and_then(|v| unpack(v).ok()))
    }
}

/// No pack is anywhere near this.
const MOST: usize = 256 * 1024 * 1024;

fn read(v: &[u8]) -> Option<Pack> {
    let size = usize::try_from(zstd::zstd_safe::get_frame_content_size(v).ok()??).ok()?.min(MOST);
    let all: Vec<(i64, serde_bytes::ByteBuf)> = rmp_serde::from_slice(&zstd::bulk::decompress(v, size).ok()?).ok()?;
    Some(all.into_iter().map(|(seq, v)| (seq, v.into_vec())).collect())
}

/// Stores a page's events together. Only for a page none of whose events are here yet.
pub fn write(tx: &Connection, room: i64, at: i64, events: &[(i64, &[u8])]) -> Sql<()> {
    let fail = |e: Box<dyn std::error::Error + Send + Sync>| aza_store::rusqlite::Error::ToSqlConversionFailure(e);
    let all: Vec<(i64, &serde_bytes::Bytes)> = events.iter().map(|(seq, v)| (*seq, serde_bytes::Bytes::new(v))).collect();
    let plain = rmp_serde::to_vec(&all).map_err(|e| fail(Box::new(e)))?;
    let v = zstd::bulk::compress(&plain, super::LEVEL).map_err(|e| fail(Box::new(e)))?;
    tx.prepare_cached("INSERT OR REPLACE INTO packs (room, at, v) VALUES (?1, ?2, ?3)")?.execute(params![room, at, v])?;
    Ok(())
}
