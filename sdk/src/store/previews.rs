//! A small one of every picture, kept for as long as its message is (`history::pictures`).
//! Which pages' pictures are all here is known by the page's shape: a page that's made again
//! with another picture in it has another.

use std::collections::BTreeSet;

use aza_store::rusqlite::{OptionalExtension, params};

use super::pages::Reader;
use super::{Store, hash, room_n_of, store_err};
use crate::error::Result;
use crate::timeline::item::Row;

pub const SCHEMA: &str = "
    CREATE TABLE previews (k INTEGER PRIMARY KEY, v BLOB NOT NULL) STRICT;
    CREATE TABLE previewed (room INTEGER NOT NULL, at INTEGER NOT NULL, shape BLOB NOT NULL, PRIMARY KEY (room, at)) STRICT, WITHOUT ROWID;";

/// A page as it is now: its chat, its place and its shape, which is another once what it says is.
pub type PageId = (i64, i64, Vec<u8>);

/// A page with pictures there's no small one of.
#[derive(Clone, Debug)]
pub struct Unpictured {
    pub id: PageId,
    /// Their sources, as messages name them.
    pub missing: Vec<String>,
}

impl Store {
    /// The next pages to have small pictures made for: those of `open`, then the newest.
    pub async fn unpictured(&self, open: Option<String>, but: Vec<PageId>, most: usize) -> Result<Vec<Unpictured>> {
        self.call(move |c| {
            let open = open.map(|id| room_n_of(c, &id)).transpose()?.flatten();
            // Bytes 14 and 15 of a shape say how many pictures there are.
            let mut st = c.prepare_cached(
                "SELECT p.room, p.at, p.shape FROM pages p
                 LEFT JOIN previewed d ON d.room = p.room AND d.at = p.at AND d.shape = p.shape
                 WHERE p.fresh = 1 AND substr(p.shape, 15, 2) <> x'0000' AND d.at IS NULL
                 ORDER BY p.room IS ?1 DESC, p.ts DESC",
            )?;
            let but: std::collections::HashSet<PageId> = but.into_iter().collect();
            let mut found = Vec::with_capacity(most);
            let mut all = st.query([open])?;
            while let Some(r) = all.next()? {
                let id: PageId = (r.get(0)?, r.get(1)?, r.get(2)?);
                if !but.contains(&id) {
                    found.push(id);
                    if found.len() == most {
                        break;
                    }
                }
            }
            let mut rows = c.prepare_cached("SELECT v FROM page_rows WHERE room = ?1 AND at = ?2")?;
            let mut known = c.prepare_cached("SELECT 1 FROM previews WHERE k = ?1")?;
            let mut out = Vec::with_capacity(found.len());
            for id in found {
                let mut missing = BTreeSet::new();
                let v: Vec<u8> = rows.query_row(params![id.0, id.1], |r| r.get(0)).optional()?.unwrap_or_default();
                for row in super::pages::unpack::<Vec<Row>>(&v).unwrap_or_default() {
                    if let Some(source) = row.message().and_then(|m| m.content.thumbnail())
                        && !known.exists([hash(source)])?
                    {
                        missing.insert(source.to_owned());
                    }
                }
                out.push(Unpictured { id, missing: missing.into_iter().collect() });
            }
            Ok(out)
        })
        .await
    }

    /// Keeps small pictures of a page. `all`: those are the last it was missing, and it isn't looked at again.
    pub async fn pictured(&self, page: Unpictured, pictures: Vec<(String, Vec<u8>)>, all: bool) -> Result<()> {
        let kept = self.db.write(move |tx| {
            let c = tx.raw();
            for (source, v) in &pictures {
                c.prepare_cached("INSERT OR REPLACE INTO previews (k, v) VALUES (?1, ?2)")?.execute(params![hash(source), v])?;
            }
            if all {
                c.prepare_cached("INSERT OR REPLACE INTO previewed (room, at, shape) VALUES (?1, ?2, ?3)")?.execute(params![page.id.0, page.id.1, page.id.2])?;
            }
            Ok(())
        });
        kept.await.map_err(store_err)
    }
}

impl Reader {
    /// A picture small, if it's here.
    pub fn preview(&self, source: &str) -> aza_store::Pending<Option<Vec<u8>>> {
        let k = hash(source);
        self.db.read(move |db| {
            let v = db.raw().prepare_cached("SELECT v FROM previews WHERE k = ?1 AND v <> x''")?.query_row([k], |r| r.get(0)).optional()?;
            Ok(v)
        })
    }
}

#[cfg(all(test, not(target_arch = "wasm32")))]
mod tests {
    use super::*;
    use crate::model::EvRecord;
    use crate::store::Batch;
    use serde_json::json;

    fn event(seq: i64, content: serde_json::Value) -> EvRecord {
        let raw = json!({ "event_id": format!("${seq}"), "type": "m.room.message", "sender": "@a:x", "origin_server_ts": 1_700_000_000_000_i64 + seq * 1000, "content": content }).to_string();
        EvRecord { seq, raw, clear: None, shield: None, utd: None, txn: None, redacted_by: None }
    }

    fn photo(name: &str) -> serde_json::Value {
        json!({ "msgtype": "m.image", "body": "a.jpg", "url": format!("mxc://x/{name}"), "info": { "w": 10, "h": 10 } })
    }

    #[test]
    fn each_picture_is_asked_for_once_and_the_open_chat_first() {
        tokio::runtime::Builder::new_current_thread().build().unwrap().block_on(async {
            let dir = std::env::temp_dir().join(format!("chat-previews-{}", std::process::id()));
            let _ = std::fs::remove_dir_all(&dir);
            let s = Store::open(dir.to_str().unwrap(), &[0; 32]).await.unwrap();
            let r = Reader::new(&s, "@a:x");
            let mut b = Batch::default();
            for (room, first) in [("!old:x", 0), ("!new:x", 5000)] {
                for n in first..first + 1024 {
                    let content = if n % 300 == 0 { photo(&format!("{room}{}", n / 600)) } else { json!({ "msgtype": "m.text", "body": "hi" }) };
                    b.event(room, &event(n, content)).unwrap();
                }
            }
            s.commit(b, false).await.unwrap();
            while !s.index("@a:x", None, 8, true).await.unwrap().is_empty() {}
            let all = s.unpictured(None, vec![], 16).await.unwrap();
            assert!(all.iter().all(|p| p.missing.len() == 1));
            let first = |all: &[Unpictured]| all[0].missing[0].contains("!new");
            assert!(first(&all));
            assert!(!first(&s.unpictured(Some("!old:x".into()), vec![], 16).await.unwrap()));
            let mut asked = 0;
            while let Some(p) = s.unpictured(None, vec![], 1).await.unwrap().pop() {
                asked += p.missing.len();
                let got = p.missing.iter().map(|m| (m.clone(), vec![7])).collect();
                s.pictured(p, got, true).await.unwrap();
            }
            // Eight photos, of which some are the same one sent again.
            let sources: BTreeSet<_> = all.iter().flat_map(|p| &p.missing).cloned().collect();
            assert_eq!(asked, sources.len());
            for source in &sources {
                assert_eq!(r.preview(source).await.unwrap(), Some(vec![7]));
            }
            assert_eq!(r.preview("another").await.unwrap(), None);
            s.close();
            std::fs::remove_dir_all(dir).unwrap();
        });
    }
}
