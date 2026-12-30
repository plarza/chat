//! What must not be lost, or tried twice, when the app ends in the middle.

use std::rc::Rc;

use serde_json::json;

use crate::client::{Client, RoomState};
use crate::error::Error;
use crate::history::pictures;
use crate::media::{Blob, Upload};
use crate::model::RoomRecord;
use crate::timeline::send::{self, State};
use crate::{perf, rt, shut};

const ROOM: &str = "!0:example.org";

fn folder(name: &str) -> String {
    let dir = std::env::temp_dir().join(format!("chat-keeping-{name}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    dir.to_str().unwrap().to_owned()
}

async fn open(dir: &str) -> Client {
    let c = perf::open_fixture(dir).await;
    let mut rec = RoomRecord { id: ROOM.into(), joined_count: 2, ..Default::default() };
    rec.set_state("m.room.create", "", r#"{"type":"m.room.create","content":{"room_version":"11"}}"#.into());
    c.rooms.borrow_mut().insert(ROOM.into(), RoomState::new(rec));
    c
}

fn file(id: &str, size: usize) -> Option<Rc<Upload>> {
    let data: Blob = vec![0; size].into();
    Some(Rc::new(Upload { local_id: id.into(), data, mimetype: "video/mp4".into(), filename: "film.mp4".into(), thumbnail: None, cancelled: Default::default() }))
}

fn run(f: impl FnOnce() -> futures_util::future::LocalBoxFuture<'static, ()> + Send + 'static) {
    futures::executor::block_on(rt::on_engine(f)).unwrap();
}

/// The queue as the next start finds it.
async fn again(c: Client, dir: &str) -> Client {
    shut(&c, dir).await;
    drop(c);
    let c = open(dir).await;
    let queue = send::load(&c.store).await.unwrap();
    c.sends.replace(queue);
    send::restore(&c).await.unwrap();
    c
}

#[test]
fn a_file_too_large_to_keep_says_so_after_a_start() {
    run(|| Box::pin(async {
        let dir = folder("large");
        let c = open(&dir).await;
        let content = |n: &str| json!({ "msgtype": "m.video", "body": n, "filename": n, "info": { "mimetype": "video/mp4", "size": 1 } });
        send::enqueue(&c, ROOM, "m.room.message", content("small"), None, file("small", 64)).await.unwrap();
        send::enqueue(&c, ROOM, "m.room.message", content("large"), None, file("large", (128 << 20) + 1)).await.unwrap();
        for _ in 0..2 {
            let c = again(c.clone(), &dir).await;
            let row = |id: &str| {
                let sends = c.sends.borrow();
                let e = sends.echoes.iter().find(|e| e.file.as_ref().is_some_and(|f| f.local_id == id)).unwrap();
                let source = c.with_room(ROOM, |r| {
                    let row = send::echo_item(&crate::timeline::Ctx { c: &c, room: r, base: &[], positions: &Default::default(), agg: &Default::default(), ignored: &Default::default() }, e);
                    serde_json::to_value(row).unwrap().to_string()
                });
                (e.state.clone(), e.upload.is_some(), source.unwrap())
            };
            let (state, bytes, shown) = row("small");
            assert!(state == State::Sending && bytes && shown.contains(r#"{\"local\":\"small\"}"#), "{shown}");
            let (state, bytes, shown) = row("large");
            assert!(matches!(state, State::Failed { recoverable: false, .. }) && !bytes);
            assert!(shown.contains(r#"{\"local\":\"large\"}"#), "it can be told which it was: {shown}");
            shut(&c, &dir).await;
        }
        let c = again(open(&dir).await, &dir).await;
        let id = c.sends.borrow().echoes.iter().find(|e| matches!(e.state, State::Failed { .. })).unwrap().id.clone();
        assert!(send::retry(&c, ROOM, &id).await.is_err());
        assert!(send::cancel(&c, ROOM, &id).await.unwrap());
        let c = again(c, &dir).await;
        assert_eq!(c.sends.borrow().echoes.len(), 1);
        shut(&c, &dir).await;
        std::fs::remove_dir_all(dir).unwrap();
    }));
}

#[test]
fn what_could_not_be_stored_is_not_said_to_be_on_its_way() {
    run(|| Box::pin(async {
        let dir = folder("full");
        let c = open(&dir).await;
        c.store.close();
        let sent = send::enqueue(&c, ROOM, "m.room.message", json!({ "msgtype": "m.text", "body": "lost" }), None, None).await;
        assert!(matches!(sent, Err(Error::Store(_) | Error::Cancelled | Error::Full)), "{sent:?}");
        assert!(c.sends.borrow().echoes.is_empty());
        shut(&c, &dir).await;
        std::fs::remove_dir_all(dir).unwrap();
    }));
}

#[test]
fn a_picture_that_ended_the_app_is_not_tried_again() {
    run(|| Box::pin(async {
        let dir = folder("picture");
        let ended = |c: &Client| c.fatal.has("mxc://example.org/huge");
        let c = open(&dir).await;
        pictures::load(&c).await.unwrap();
        assert!(!ended(&c));
        pictures::mark(&c.store, Some("mxc://example.org/huge")).await.unwrap();
        // The account closes while the picture is worked on, and the app is ended later: it's not the picture's doing.
        shut(&c, &dir).await;
        let c = open(&dir).await;
        pictures::load(&c).await.unwrap();
        assert!(!ended(&c));
        // The app ends in the middle: nobody closes anything.
        pictures::mark(&c.store, Some("mxc://example.org/huge")).await.unwrap();
        c.store.close();
        c.keys.take();
        for _ in 0..3 {
            let c = open(&dir).await;
            pictures::load(&c).await.unwrap();
            assert!(ended(&c));
            assert!(pictures::one(&c, "mxc://example.org/huge").await.unwrap().is_empty());
            shut(&c, &dir).await;
        }
        std::fs::remove_dir_all(dir).unwrap();
    }));
}
