//! The store's side of `crate::oracle`: does what a list of steps says, and answers what it's asked then.

use std::sync::Arc;

use aza_store::rusqlite::types::ValueRef;
use serde_json::{Value, json};

use super::pages::{Over, People, Reader};
use super::{Batch, Events, Request, Store, decode};
use crate::model::{EvRecord, Event, Named, Names};

const KEY: [u8; 32] = [7; 32];

fn wait<T>(f: impl Future<Output = T>) -> T {
    tokio::runtime::Builder::new_current_thread().enable_all().build().unwrap().block_on(f)
}

fn hex(b: &[u8]) -> String {
    b.iter().map(|b| format!("{b:02x}")).collect()
}

fn texts(v: &Value) -> Vec<String> {
    v.as_array().into_iter().flatten().filter_map(Value::as_str).map(str::to_owned).collect()
}

fn records(v: &Value) -> Vec<EvRecord> {
    v.as_array().into_iter().flatten().map(|e| serde_json::from_value(e.clone()).unwrap()).collect()
}

/// `{dir, me, steps: [[write, …], …], people: {room: …}, asks: [[what, …], …]}`: the answers.
pub fn run(a: &Value) -> Option<Vec<u8>> {
    wait(async {
        let s = Store::open(a["dir"].as_str()?, &KEY).await.unwrap();
        for step in a["steps"].as_array()? {
            let mut b = Batch::default();
            for w in step.as_array()? {
                let (kind, key) = (w[0].as_str()?, w[1].as_str()?);
                match kind {
                    "event" => {
                        if let Some(e) = Event::parse(serde_json::from_value(w[2].clone()).unwrap()) {
                            b.parsed_event(key, &e).unwrap();
                        }
                    }
                    "drop" => b.del_event(key, w[2].as_i64()?),
                    "clear" => b.clear_events(key),
                    "leave" => b.del_room(key),
                    "meta" => b.meta(key, &w[2]).unwrap(),
                    "file" => b.file(key, w[2].as_str()?.as_bytes().to_vec().into()),
                    "index" => {
                        s.commit(std::mem::take(&mut b), false).await.unwrap();
                        s.index(a["me"].as_str()?, Some(key.to_owned()), 3, w[2] == true).await.unwrap();
                    }
                    "small" => while s.compact().await.unwrap() {},
                    _ => return None,
                }
            }
            s.commit(b, false).await.unwrap();
        }
        let me = a["me"].as_str()?;
        while !s.index(me, None, 8, true).await.unwrap().is_empty() {}
        let reader = Reader::new(&s, me);
        for (room, p) in a["people"].as_object()? {
            let by_user = p["names"].as_object()?.iter().map(|(u, n)| (u.clone(), Named { name: n[0].as_str().unwrap().into(), avatar: n[1].as_str().map(str::to_owned), membership: "join".into(), ambiguous: n[2] == true }));
            reader.meet(room, Some(People {
                names: Arc::new(Names { by_user: by_user.collect() }),
                ignored: texts(&p["ignored"]).into_iter().collect(),
                receipts: p["receipts"].as_array()?.iter().map(|r| (r[0].as_i64().unwrap(), r[1].as_str().unwrap().into(), r[2].as_u64().unwrap())).collect(),
                whole: p["whole"] == true,
                over: Arc::new(Over { pending: records(&p["pending"]), gone: texts(&p["gone"]).into_iter().collect(), pages: p["pages"].as_array()?.iter().filter_map(Value::as_i64).collect() }),
            }));
        }
        let mut out = vec![];
        let ids = |e: Vec<EvRecord>| e.into_iter().map(|e| json!([e.seq, e.raw, e.clear, e.redacted_by])).collect::<Vec<_>>();
        for k in a["asks"].as_array()? {
            let room = k[1].as_str().unwrap_or_default().to_owned();
            out.push(match k[0].as_str()? {
                "before" => json!(ids(s.events_before(&room, k[2].as_i64()?, k[3].as_u64()? as u32).await.unwrap())),
                "range" => json!(ids(s.history_range(&room, k[2].as_i64()?, k[3].as_i64()?, k[4] == true, 5).await.unwrap())),
                "positions" => json!(s.positions(&room, texts(&k[2])).await.unwrap()),
                "edits" => json!(s.message_edits(&room, texts(&k[2])).await.unwrap().into_iter().map(|e| e.event_id).collect::<Vec<_>>()),
                "by_id" => json!(s.events_by_id(texts(&k[2])).await.unwrap().into_iter().map(|(r, e)| json!([r, e.seq])).collect::<Vec<_>>()),
                "waiting" => {
                    let mut all: Vec<_> = s.waiting_for(texts(&k[2])).await.unwrap().into_iter().map(|(r, e)| (r, e.seq)).collect();
                    all.sort();
                    json!(all)
                }
                "missing" => {
                    let mut all = s.missing_sessions().await.unwrap();
                    all.sort();
                    json!(all)
                }
                "about" => json!(s.about(&room, k[2].as_str()?).await.unwrap().into_iter().map(|e| e.event_id).collect::<Vec<_>>()),
                "meta" => s.meta::<Value>(&room).await.unwrap().unwrap_or(Value::Null),
                "file" => json!(s.file(&room).await.unwrap().map(|b| String::from_utf8(b).unwrap())),
                "table" => {
                    reader.expect(&room, k[3].as_i64()?..k[4].as_i64()?);
                    let only = k[5].as_array().map(|o| o.iter().filter_map(Value::as_i64).collect());
                    json!(hex(&reader.table(room, k[2].as_i64()?, only, false).await.unwrap()))
                }
                "pages" => json!(hex(&reader.pages(room, k[2].as_array()?.iter().filter_map(Value::as_i64).collect(), false).await.unwrap())),
                "find_page" => json!(reader.find(room, k[2].as_str().map(str::to_owned), k[3].as_u64()?).await.unwrap()),
                "unpictured" => json!(s.unpictured(k[1].as_str().map(str::to_owned), vec![], 8).await.unwrap().into_iter().map(|p| json!([p.id.0, p.id.1, p.missing])).collect::<Vec<_>>()),
                "search" => {
                    let q = &k[1];
                    let r = Request {
                        term: q["term"].as_str()?.into(),
                        rooms: q["rooms"].as_array().map(|_| texts(&q["rooms"])),
                        ignored: texts(&q["ignored"]).into_iter().collect(),
                        before: q["before"].as_i64(),
                        limit: q["limit"].as_u64()? as u32,
                        sender: q["sender"].as_str().map(str::to_owned),
                        from: q["from"].as_u64(),
                        to: q["to"].as_u64(),
                        is: serde_json::from_value(q["is"].clone()).unwrap(),
                    };
                    let hits = s.find(r, true).await.unwrap();
                    json!(hits.into_iter().map(|h| json!([h.cursor, h.id, h.room, h.sender, h.ts, h.body, h.emotes, h.still])).collect::<Vec<_>>())
                }
                _ => return None,
            });
        }
        s.close();
        Some(json!(out).to_string().into_bytes())
    })
}

/// Everything in the store's file that two of them made of the same steps should agree on.
pub fn dump(a: &Value) -> Option<Vec<u8>> {
    wait(async {
        let s = Store::open(a["dir"].as_str()?, &KEY).await.unwrap();
        let codec = s.codec();
        let out = s.call(move |c| {
            let mut out = serde_json::Map::new();
            for sql in [
                "SELECT id, n FROM rooms ORDER BY n",
                "SELECT room, target, seq FROM message_links ORDER BY 1, 2, 3",
                "SELECT room, target, folds, seq FROM links ORDER BY 1, 2, 3, 4",
                "SELECT room, at, linked, ts FROM pages ORDER BY 1, 2",
                "SELECT room, at FROM packs ORDER BY 1, 2",
                "SELECT k FROM meta WHERE k NOT IN ('pages', 'zat', 'zdone', 'zdict') ORDER BY 1",
                "SELECT k, v FROM files ORDER BY 1",
                "SELECT n, room, seq, h, utd, body, sender, ts, emotes, hex(v) IN ('02') FROM events ORDER BY n",
                "PRAGMA integrity_check",
            ] {
                let mut st = c.prepare(sql)?;
                let count = st.column_count();
                let rows = st.query_map([], |r| {
                    (0..count).map(|i| Ok(match r.get_ref(i)? {
                        ValueRef::Null => Value::Null,
                        ValueRef::Integer(n) => json!(n),
                        ValueRef::Real(n) => json!(n),
                        ValueRef::Text(t) => json!(String::from_utf8_lossy(t)),
                        ValueRef::Blob(b) => json!(String::from_utf8_lossy(b)),
                    })).collect::<aza_store::rusqlite::Result<Vec<_>>>()
                })?.collect::<aza_store::rusqlite::Result<Vec<_>>>()?;
                out.insert(sql.into(), json!(rows));
            }
            let events = Events::new(c, codec.as_deref());
            let all: Vec<_> = c.prepare("SELECT room, seq, v FROM events ORDER BY room, seq")?.query_map([], |r| Ok(json!(events.of(r, 0)?)))?.collect::<aza_store::rusqlite::Result<_>>()?;
            out.insert("events".into(), json!(all));
            // Compressed or not, each says the same.
            let plain: i64 = c.query_row("SELECT count(*) FROM events WHERE substr(v, 1, 1) = x'00'", [], |r| r.get(0))?;
            out.insert("plain".into(), json!(plain));
            let _ = decode(None, &[]);
            Ok(Value::Object(out))
        }).await.unwrap();
        s.close();
        Some(out.to_string().into_bytes())
    })
}
