//! The account's own store (IndexedDB in the browser, SQLite on iPhone): rooms, their events, and
//! small values.
//!
//! Every value is encrypted (XChaCha20-Poly1305, the key wrapped by the account's store key);
//! keys are room ids and sequence numbers. A sync response is one transaction: its rooms, its
//! events and the position it moved to commit together or not at all.

use matrix_sdk_store_encryption::{EncryptedValue, StoreCipher};
use serde::Serialize;
use serde::de::DeserializeOwned;
use crate::error::{Error, Result};
use crate::rt::{self, Key, Op};
use crate::model::{EvRecord, RoomRecord};

pub const META: &str = "meta";
pub const ROOMS: &str = "rooms";
pub const EVENTS: &str = "events";
pub const MEDIA: &str = "media";

pub struct Store {
    db: rt::Db,
    cipher: StoreCipher,
    pub name: String,
}

fn store_err(e: impl std::fmt::Display) -> Error {
    Error::Store(e.to_string())
}

pub fn event_key(room: &str, seq: i64) -> Key {
    Key::Ev(room.to_owned(), seq)
}

fn key(k: &str) -> Key {
    Key::Str(k.to_owned())
}

impl Store {
    pub async fn open(prefix: &str, key: &[u8; 32]) -> Result<Store> {
        let name = rt::db_name(prefix);
        let db = rt::db_open(&name, &[META, ROOMS, EVENTS, MEDIA]).await.map_err(store_err)?;
        let wrapped = rt::db_get(&db, META, &self::key("cipher")).await.map_err(store_err)?;
        let cipher = match wrapped {
            Some(w) => StoreCipher::import_with_key(key, &w).map_err(|_| Error::Store("The store's key doesn't open it".into()))?,
            None => {
                let c = StoreCipher::new().map_err(store_err)?;
                let w = c.export_with_key(key).map_err(store_err)?;
                rt::db_write(&db, vec![Op::Put(META, self::key("cipher"), w)], true).await.map_err(store_err)?;
                c
            }
        };
        Ok(Store { db, cipher, name })
    }

    pub fn close(&self) {
        rt::db_close(&self.db);
    }

    pub fn seal<T: Serialize>(&self, value: &T) -> Result<Vec<u8>> {
        let plain = rmp_serde::to_vec_named(value).map_err(store_err)?;
        let enc = self.cipher.encrypt_value_data(plain).map_err(store_err)?;
        rmp_serde::to_vec(&enc).map_err(store_err)
    }

    pub fn open_value<T: DeserializeOwned>(&self, bytes: &[u8]) -> Result<T> {
        let enc: EncryptedValue = rmp_serde::from_slice(bytes).map_err(store_err)?;
        let plain = self.cipher.decrypt_value_data(enc).map_err(store_err)?;
        rmp_serde::from_slice(&plain).map_err(store_err)
    }

    pub async fn meta<T: DeserializeOwned>(&self, key: &str) -> Result<Option<T>> {
        match rt::db_get(&self.db, META, &self::key(key)).await.map_err(store_err)? {
            Some(b) => Ok(Some(self.open_value(&b)?)),
            None => Ok(None),
        }
    }

    /// One room's record.
    pub async fn room(&self, id: &str) -> Result<Option<RoomRecord>> {
        match rt::db_get(&self.db, ROOMS, &Key::Str(id.to_owned())).await.map_err(store_err)? {
            Some(b) => Ok(Some(self.open_value(&b)?)),
            None => Ok(None),
        }
    }

    pub async fn rooms(&self) -> Result<Vec<RoomRecord>> {
        let all = rt::db_all(&self.db, ROOMS, None).await.map_err(store_err)?;
        let mut out = Vec::with_capacity(all.len());
        for v in all {
            match self.open_value::<RoomRecord>(&v) {
                Ok(r) => out.push(r),
                Err(e) => rt::warn(&format!("[store] a room record doesn't read: {e}")),
            }
        }
        Ok(out)
    }

    /// Up to `count` of a room's events before `before` (exclusive), oldest first.
    pub async fn events_before(&self, room: &str, before: i64, count: u32) -> Result<Vec<EvRecord>> {
        let lo = event_key(room, i64::MIN / 2);
        let hi = event_key(room, before - 1);
        let mut rows = rt::db_last(&self.db, EVENTS, &lo, &hi, count).await.map_err(store_err)?;
        rows.reverse();
        let mut out = Vec::with_capacity(rows.len());
        for v in rows {
            if let Ok(e) = self.open_value::<EvRecord>(&v) {
                out.push(e);
            }
        }
        Ok(out)
    }

    /// Every stored event of one room, oldest first.
    pub async fn room_events(&self, room: &str) -> Result<Vec<EvRecord>> {
        let (lo, hi) = (event_key(room, i64::MIN / 2), event_key(room, i64::MAX / 2));
        let rows = rt::db_all(&self.db, EVENTS, Some((&lo, &hi))).await.map_err(store_err)?;
        Ok(rows.into_iter().filter_map(|v| self.open_value::<EvRecord>(&v).ok()).collect())
    }

    pub async fn media(&self, key: &str) -> Result<Option<Vec<u8>>> {
        match rt::db_get(&self.db, MEDIA, &self::key(key)).await.map_err(store_err)? {
            Some(b) => Ok(Some(self.open_value::<serde_bytes_vec::Bytes>(&b)?.0)),
            None => Ok(None),
        }
    }

    pub async fn commit(&self, batch: Batch, durable: bool) -> Result<()> {
        rt::db_write(&self.db, batch.ops, durable).await.map_err(store_err)
    }
}

/// Writes collected to commit as one.
#[derive(Default)]
pub struct Batch {
    ops: Vec<Op>,
}

impl Batch {
    pub fn is_empty(&self) -> bool {
        self.ops.is_empty()
    }
    pub fn meta<T: Serialize>(&mut self, store: &Store, key: &str, value: &T) -> Result<()> {
        self.ops.push(Op::Put(META, self::key(key), store.seal(value)?));
        Ok(())
    }
    pub fn del_meta(&mut self, key: &str) {
        self.ops.push(Op::Delete(META, self::key(key)));
    }
    pub fn room(&mut self, store: &Store, room: &RoomRecord) -> Result<()> {
        self.ops.push(Op::Put(ROOMS, Key::Str(room.id.clone()), store.seal(room)?));
        Ok(())
    }
    pub fn del_room(&mut self, room: &str) {
        self.ops.push(Op::Delete(ROOMS, Key::Str(room.to_owned())));
        self.clear_events(room);
    }
    pub fn event(&mut self, store: &Store, room: &str, ev: &EvRecord) -> Result<()> {
        self.ops.push(Op::Put(EVENTS, event_key(room, ev.seq), store.seal(ev)?));
        Ok(())
    }
    pub fn del_event(&mut self, room: &str, seq: i64) {
        self.ops.push(Op::Delete(EVENTS, event_key(room, seq)));
    }
    pub fn clear_events(&mut self, room: &str) {
        self.ops.push(Op::DeleteRange(EVENTS, event_key(room, i64::MIN / 2), event_key(room, i64::MAX / 2)));
    }
    pub fn del_media(&mut self, key: &str) {
        self.ops.push(Op::Delete(MEDIA, self::key(key)));
    }
    pub fn media(&mut self, store: &Store, key: &str, bytes: Vec<u8>) -> Result<()> {
        self.ops.push(Op::Put(MEDIA, self::key(key), store.seal(&serde_bytes_vec::Bytes(bytes))?));
        Ok(())
    }
}

/// Bytes that serialize as one binary blob, not an array of numbers.
mod serde_bytes_vec {
    use serde::{Deserialize, Deserializer, Serialize, Serializer};

    pub struct Bytes(pub Vec<u8>);

    impl Serialize for Bytes {
        fn serialize<S: Serializer>(&self, s: S) -> Result<S::Ok, S::Error> {
            s.serialize_bytes(&self.0)
        }
    }
    impl<'de> Deserialize<'de> for Bytes {
        fn deserialize<D: Deserializer<'de>>(d: D) -> Result<Self, D::Error> {
            struct V;
            impl<'de> serde::de::Visitor<'de> for V {
                type Value = Bytes;
                fn expecting(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
                    f.write_str("bytes")
                }
                fn visit_bytes<E>(self, v: &[u8]) -> Result<Bytes, E> {
                    Ok(Bytes(v.to_vec()))
                }
                fn visit_byte_buf<E>(self, v: Vec<u8>) -> Result<Bytes, E> {
                    Ok(Bytes(v))
                }
            }
            d.deserialize_byte_buf(V)
        }
    }
}
