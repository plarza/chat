//! Offline engine benchmark. Run with `cargo test --lib perf::incoming -- --ignored --nocapture`.
//! For process CPU and peak RSS, run the printed test binary under /usr/bin/time -l.

use serde_json::json;
use super::*;
use crate::api::Session;
use crate::client::RoomState;
use crate::model::{Ev, EvRecord, Event, RoomRecord};
use std::cell::Cell;
use std::collections::BTreeSet;
use std::rc::Rc;
use std::time::Instant;

const ROOM: &str = "!0:example.org";
const TOPIC: &str = "timeline:!0:example.org";

fn event(n: i64) -> Ev {
    let raw = json!({
        "event_id": format!("$message-{n}"),
        "sender": "@visitor:example.org", "origin_server_ts": 1_790_000_000_000_i64 + n * 1000,
        "type": "m.room.message", "content": {"msgtype":"m.text", "body": format!("Message number {n}")}
    });
    Rc::new(
        Event::parse(EvRecord {
            seq: n,
            raw: raw.to_string(),
            clear: None,
            shield: None,
            utd: None,
            txn: None,
            redacted_by: None,
        })
        .unwrap(),
    )
}

#[test]
#[ignore = "offline benchmark"]
fn incoming() {
    futures::executor::block_on(rt::on_engine(|| {
        Box::pin(async {
            let dir = std::env::temp_dir().join(format!("chat-perf-{}", std::process::id()));
            std::fs::create_dir(&dir).unwrap();
            let prefix = dir.to_str().unwrap();
            signin::fixture(Session {
                homeserver: "https://example.org".into(),
                user_id: "@me:example.org".into(),
                device_id: "TEST".into(),
                access_token: String::new(),
                refresh_token: None,
                expires_at: None,
                oauth: None,
            });
            let bytes = Rc::new(Cell::new(0));
            let emitted = bytes.clone();
            let c = open(
                prefix,
                &[42; 32],
                Box::new(move |_, _, data| {
                    emitted.set(emitted.get() + data.len());
                }),
                false,
            )
            .await
            .unwrap();

            let ids: Vec<_> = (0..200).map(|i| format!("!{i}:example.org")).collect();
            for id in &ids {
                let mut rec = RoomRecord {
                    id: id.clone(),
                    joined_count: 2,
                    ..Default::default()
                };
                rec.set_state(
                    "m.room.create",
                    "",
                    r#"{"type":"m.room.create","content":{"room_version":"11"}}"#.into(),
                );
                let mut r = RoomState::new(rec);
                r.floor = i64::MIN;
                let n = if id == ROOM { 3000 } else { 100 };
                r.events = Some((0..n).map(event).collect());
                c.rooms.borrow_mut().insert(id.clone(), r);
            }
            c.refresh(&ids.iter().cloned().collect());
            ops::subscribe(&c, TOPIC).await.unwrap();

            let mut seq = 3000;
            for (label, window) in [("open", 40), ("scrolled", 1000), ("other rooms", 0)] {
                if window > 0 {
                    c.views.borrow_mut().get_mut(ROOM).unwrap().window = window;
                    timeline::refresh(&c, ROOM);
                }
                let count = 400;
                let batch: Vec<_> = (seq..seq + count).map(event).collect();
                seq += count;
                bytes.set(0);
                let start = Instant::now();
                for (i, e) in batch.into_iter().enumerate() {
                    let id = if window > 0 {
                        ROOM
                    } else {
                        &ids[1 + i % (ids.len() - 1)]
                    };
                    c.with_room_mut(id, |r| {
                        r.rec.activity = e.ts;
                        r.events.as_mut().unwrap().push(e);
                    });
                    c.refresh(&BTreeSet::from([id.to_owned()]));
                }
                println!(
                    "{label}: {:.2} µs/arrival, {} bytes emitted/arrival",
                    start.elapsed().as_secs_f64() * 1e6 / count as f64,
                    bytes.get() / count as usize
                );
            }
            ops::unsubscribe(&c, TOPIC);
            println!(
                "Retained events after close: {}",
                c.with_room(ROOM, |r| r.events().len()).unwrap()
            );
            close(&c);
            drop(c);
            delete_stores(prefix).await.unwrap();
        })
    }));
}

/// Train on the first 2,000 events. Evaluate on unseen messages with varied
/// senders and bodies. All candidates must decode to the original bytes.
#[test]
#[ignore = "offline benchmark"]
fn compression() {
    let messages: Vec<_> = (0..6000)
        .map(|i| {
            let mut rec = event(i).rec.clone();
            rec.raw = rec
                .raw
                .replace("visitor", &format!("visitor{}", i % 29))
                .replace(
                    "Message number",
                    [
                        "Good morning",
                        "A quick question about the meeting",
                        "✨",
                        "OK",
                        "See you tomorrow",
                    ][i as usize % 5],
                );
            store::pack(&rec).unwrap()
        })
        .collect();
    let (samples, test) = messages.split_at(2000);
    for mode in ["trained", "raw-64k", "raw-16k", "raw-4k", "plain"] {
        let start = Instant::now();
        let dict = match mode {
            "trained" => zstd::dict::from_samples(samples, 65536).unwrap(),
            "plain" => Vec::new(),
            _ => samples
                .iter()
                .flatten()
                .copied()
                .take(match mode {
                    "raw-64k" => 65536,
                    "raw-16k" => 16384,
                    _ => 4096,
                })
                .collect(),
        };
        let mut encoder = zstd::bulk::Compressor::with_dictionary(3, &dict).unwrap();
        let mut decoder = zstd::bulk::Decompressor::with_dictionary(&dict).unwrap();
        let setup = start.elapsed();
        let start = Instant::now();
        let rows: Vec<_> = test.iter().map(|e| encoder.compress(e).unwrap()).collect();
        let encoded = start.elapsed();
        let start = Instant::now();
        for (input, output) in test.iter().zip(&rows) {
            assert_eq!(decoder.decompress(output, input.len()).unwrap(), *input);
        }
        println!(
            "{mode}: setup {setup:?}, encode {encoded:?}, decode {:?}, {:.1} bytes/row",
            start.elapsed(),
            rows.iter().map(Vec::len).sum::<usize>() as f64 / rows.len() as f64
        );
    }
}

/// Compare every incremental frame with a new projection over the complete
/// current history, even while the visible window, relations and readers move.
#[test]
fn indexed_updates_match_rebuild() {
    futures::executor::block_on(rt::on_engine(|| {
        Box::pin(async {
            let dir = std::env::temp_dir().join(format!("chat-projection-{}", std::process::id()));
            let prefix = dir.to_str().unwrap();
            signin::fixture(Session {
                homeserver: "https://example.org".into(),
                user_id: "@me:example.org".into(),
                device_id: "TEST".into(),
                access_token: String::new(),
                refresh_token: None,
                expires_at: None,
                oauth: None,
            });
            let c = open(prefix, &[42; 32], Box::new(|_, _, _| {}), false)
                .await
                .unwrap();
            let ids: Vec<_> = (0..35).map(|i| format!("!{i}:example.org")).collect();
            for id in &ids {
                let rec = RoomRecord {
                    id: id.clone(),
                    joined_count: 2,
                    ..Default::default()
                };
                let mut r = RoomState::new(rec);
                r.floor = i64::MIN;
                r.events = Some(vec![]);
                c.rooms.borrow_mut().insert(id.clone(), r);
            }
            c.refresh(&ids.iter().cloned().collect());
            ops::subscribe(&c, TOPIC).await.unwrap();
            for n in 0..160_i64 {
                let peer = &ids[(n as usize * 13 % 34) + 1];
                c.with_room_mut(peer, |r| {
                    r.rec.activity = n as u64 % 29;
                    r.rec.bump_stamp = n as u64 % 5;
                    r.rec.membership = if n % 7 == 1 {
                        model::Membership::Left
                    } else {
                        model::Membership::Joined
                    };
                });
                c.with_room_mut(ROOM, |r| {
                let mut e = event(n).rec.clone();
                if n % 5 == 4 {
                    let mut raw: Value = serde_json::from_str(&e.raw).unwrap();
                    raw["type"] = "m.reaction".into();
                    raw["content"] = json!({"m.relates_to":{"rel_type":"m.annotation","event_id":format!("$message-{}",n-4),"key":"🔥"}});
                    e.raw = raw.to_string();
                }
                r.place(vec![e]);
                if n % 13 == 0 {
                    r.place(vec![event(-n-1).rec.clone(), event(-n-2).rec.clone()]);
                }
                if n % 11 == 6 {
                    let seq = n - 2;
                    let mut replaced = r.events().iter().find(|e| e.rec.seq == seq).unwrap().rec.clone();
                    replaced.redacted_by = Some("@me:example.org".into());
                    r.replace(replaced).unwrap();
                }
                r.rec.receipts.insert("@reader:example.org".into(), model::Receipt {
                    event_id: format!("$message-{n}"), ts: n as u64, thread: None,
                });
                r.rec.account_data.insert("m.fully_read".into(), json!({"event_id": format!("$message-{}", n / 2)}));
                r.rec.activity = n as u64 % 31;
            });
                if n % 37 == 0 || n % 37 == 1 {
                    let ignored = if n % 37 == 0 {
                        json!({"@visitor:example.org":{}})
                    } else {
                        json!({})
                    };
                    c.account.borrow_mut().insert(
                        "m.ignored_user_list".into(),
                        json!({"ignored_users":ignored}),
                    );
                    c.account_changed();
                }
                let window = if n % 31 < 17 { 40 } else { 200 };
                c.views.borrow_mut().get_mut(ROOM).unwrap().window = window;
                c.refresh(&BTreeSet::from([ROOM.to_owned(), peer.clone()]));
                let mut fresh = client::View {
                    subscription: 0,
                    room: ROOM.to_owned(),
                    kind: client::ViewKind::Room,
                    items: vec![],
                    version: 0,
                    pagination: "idle",
                    window,
                    projection: Default::default(),
                };
                let expected = timeline::items(&c, &mut fresh);
                let views = c.views.borrow();
                let got = &views[ROOM].items;
                assert_eq!(got.len(), expected.len(), "length at {n}");
                for (x, y) in got.iter().zip(expected) {
                    assert_eq!(x.json, y.json, "row at {n}");
                }
                let rooms = c.rooms.borrow();
                let mut expected: Vec<_> = rooms
                    .values()
                    .filter(|r| r.rec.membership != model::Membership::Left)
                    .map(|r| {
                        (
                            std::cmp::Reverse((r.rec.activity, r.rec.bump_stamp)),
                            r.rec.id.clone(),
                        )
                    })
                    .collect();
                expected.sort();
                assert!(
                    c.list
                        .borrow()
                        .order
                        .iter()
                        .map(|row| &row.id)
                        .eq(expected.iter().map(|(_, id)| id)),
                    "order at {n}"
                );
            }
            ops::unsubscribe(&c, TOPIC);
            // Two cancelled readers of a closed room must never leave a
            // decoded window outside the warm set. Test the same path for
            // cancellation before a commit and for a clean window.
            let pinned = c.ensure_loaded(&ids[1]).await.unwrap();
            let second = c.ensure_loaded(&ids[1]).await.unwrap();
            c.with_room_mut(&ids[1], |r| {
                r.stage((200..400).map(event).collect());
            });
            drop(pinned);
            c.park(ids[1..].iter().map(String::as_str));
            assert_eq!(c.rooms.borrow()[&ids[1]].events().len(), 200);
            drop(second);
            assert_eq!(c.rooms.borrow()[&ids[1]].events().len(), client::TAIL);
            c.persist(store::Batch::default(), false).await.unwrap();
            for id in &ids[2..] {
                drop(c.ensure_loaded(id).await.unwrap());
            }
            assert!(c.rooms.borrow()[&ids[1]].events.is_none());
            assert!(c.rooms.borrow().values().filter(|r| r.events.is_some()).count() <= 8);
            close(&c);
            drop(c);
            delete_stores(prefix).await.unwrap();
        })
    }));
}

/// Replay a fleet of busy chats through the production sync decoder, crypto,
/// SQLCipher, search index, list and timeline projections. No network or mocks
/// of persistence. The test fixture has unique event IDs across all rooms.
#[test]
#[ignore = "offline benchmark"]
fn working_set() {
    futures::executor::block_on(rt::on_engine(|| {
        Box::pin(async {
            let dir = std::env::temp_dir().join(format!("chat-working-set-{}", std::process::id()));
            let prefix = dir.to_str().unwrap();
            signin::fixture(Session {
                homeserver: "https://example.org".into(),
                user_id: "@me:example.org".into(),
                device_id: "TEST".into(),
                access_token: String::new(),
                refresh_token: None,
                expires_at: None,
                oauth: None,
            });
            let c = open(prefix, &[42; 32], Box::new(|_, _, _| {}), false)
                .await
                .unwrap();
            c.crypto_busy.set(true);
            let start = Instant::now();
            let mut n = 0;
            for group in 0..32 {
                let mut rooms = serde_json::Map::new();
                for i in group * 8..group * 8 + 8 {
                    let timeline: Vec<_> = (0..100)
                        .map(|_| {
                            n += 1;
                            serde_json::from_str::<Value>(&event(n).rec.raw).unwrap()
                        })
                        .collect();
                    rooms.insert(format!("!{i}:example.org"), json!({"name":format!("Room {i}"),"membership":"join","joined_count":2,"timeline":timeline}));
                }
                let body = serde_json::to_vec(
                    &json!({"pos":group.to_string(),"lists":{"all":{"count":256}},"rooms":rooms}),
                )
                .unwrap();
                sync::apply(&c, &body).await.unwrap();
            }
            let ingest = start.elapsed();
            assert_eq!(c.list.borrow().order.len(), 256);
            let resident = || {
                c.rooms
                    .borrow()
                    .values()
                    .map(|r| r.events().len())
                    .sum::<usize>()
            };
            println!("Ingest: {ingest:?}. Resident parsed events: {}", resident());
            for (name, span) in [("sweep", 256), ("recent", 4)] {
                let mut us = Vec::new();
                for n in 0..256 {
                    let i = n % span;
                    let id = format!("!{i}:example.org");
                    let topic = format!("timeline:{id}");
                    let t = Instant::now();
                    ops::subscribe(&c, &topic).await.unwrap();
                    us.push(t.elapsed().as_micros());
                    assert_eq!(
                        c.with_room(&id, |r| r.events().last().unwrap().event_id.clone())
                            .unwrap(),
                        format!("$message-{}", (i + 1) * 100)
                    );
                    assert!(c.views.borrow()[&id].items.len() >= 40);
                    ops::unsubscribe(&c, &topic);
                }
                us.sort_unstable();
                println!(
                    "{name}: p50 {} p95 {} p99 {} max {} µs. Resident: {}",
                    us[127],
                    us[243],
                    us[253],
                    us[255],
                    resident()
                );
            }
            assert!(resident() <= 8 * 100);
            close(&c);
            drop(c);
            let c = open(prefix, &[42; 32], Box::new(|_, _, _| {}), false).await.unwrap();
            // The offline client intentionally does not start sync or hydrate
            // the directory. Read the records back from SQLCipher and rebuild
            // the list through the same path as a live account.
            let records = c.store.rooms().await.unwrap();
            assert_eq!(records.len(), 256);
            c.rooms.replace(records.into_iter().map(|r| (r.id.clone(), RoomState::new(r))).collect());
            let ids = c.rooms.borrow().keys().cloned().collect();
            c.refresh(&ids);
            assert_eq!(c.list.borrow().order.len(), 256);
            let cached = c.with_room(ROOM, |r| r.rec.summary.clone()).flatten().unwrap();
            assert_eq!(cached["latest"]["text"], "Message number 100");
            ops::subscribe(&c, TOPIC).await.unwrap();
            assert_eq!(c.with_room(ROOM, |r| r.events().len()), Some(100));
            ops::unsubscribe(&c, TOPIC);
            close(&c);
            drop(c);
            delete_stores(prefix).await.unwrap();
        })
    }));
}
