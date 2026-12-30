//! A small one of every picture in every chat, on the device for good, so that scrolling back
//! years shows photos and not their blurs. Fetched once the messages are in, newest first
//! across all chats and the open one before the others; what's shown large is fetched when it's
//! looked at, as ever.

use std::sync::{Arc, Mutex, OnceLock, RwLock};

use futures_channel::oneshot;
use futures_util::StreamExt;

use crate::client::Client;
use crate::error::{Error, Result};
use crate::media;
use crate::store::Store;
use crate::store::previews::PageId;

/// The shortest side asked of the server, which makes one that covers 320 by 240 of it and keeps
/// that: a pixel more, and it would keep one four times as large. The phone keeps 256 pixels of
/// its longest side, some 9 KB.
const SIDE: u32 = 240;
/// Fetched at once.
const AT_ONCE: usize = 8;
/// Pages gone through between two looks at which chat is open, and at what else is to be done.
const PAGES: usize = 4;
/// The most a picture may take where nothing can make it small.
const LARGEST: usize = 64 * 1024;

/// Makes a picture small: a JPEG 256 pixels long, or nothing if it isn't one. On any thread.
pub trait Shrink: Send + Sync {
    fn shrink(&self, bytes: &[u8]) -> Option<Vec<u8>>;
}

static SHRINK: OnceLock<Arc<dyn Shrink>> = OnceLock::new();

pub fn shrink_with(s: Arc<dyn Shrink>) {
    let _ = SHRINK.set(s);
}

/// What may be fetched now: on a connection that costs money, nothing that's only there whole.
#[derive(Clone, Copy, Debug, PartialEq)]
#[cfg_attr(target_arch = "wasm32", allow(dead_code))]
pub enum Allowed {
    Nothing,
    Small,
    All,
}

/// A browser has nothing that makes a picture small, so only those the server does.
static ALLOWED: RwLock<Allowed> = RwLock::new(if cfg!(target_arch = "wasm32") { Allowed::Small } else { Allowed::All });

/// Those who wait for another connection.
static WAITING: Mutex<Vec<oneshot::Sender<()>>> = Mutex::new(Vec::new());

#[cfg_attr(target_arch = "wasm32", allow(dead_code))]
pub fn allow(a: Allowed) {
    let Ok(mut now) = ALLOWED.write() else { return };
    if std::mem::replace(&mut *now, a) != a {
        drop(now);
        for w in WAITING.lock().map(|mut w| std::mem::take(&mut *w)).unwrap_or_default() {
            let _ = w.send(());
        }
    }
}

fn allowed() -> Allowed {
    ALLOWED.read().map(|a| *a).unwrap_or(Allowed::Nothing)
}

/// Resolves when something else may be fetched than now.
pub fn changed() -> oneshot::Receiver<()> {
    let (tx, rx) = oneshot::channel();
    if let Ok(mut w) = WAITING.lock() {
        w.retain(|w| !w.is_canceled());
        w.push(tx);
    }
    rx
}

/// Pages that have pictures which can't be fetched on this connection, or that the server fails
/// at. They're left alone until there's another connection.
#[derive(Default)]
pub struct Left {
    on: Option<Allowed>,
    pages: Vec<PageId>,
}

/// The picture that is being made small, in the store: one that takes the process with it is found there at the next start. One at a
/// time, so that no other is blamed, and memory is taken for one.
const NOW: &str = "shrinking";
/// Those that did, the latest last. They have no small one, and nobody tries again.
const ENDED: &str = "unshrinkable";
const MOST: usize = 64;

/// What was found so.
#[derive(Default)]
pub struct Fatal {
    ended: std::cell::RefCell<Vec<String>>,
    turn: async_lock::Mutex<()>,
}

impl Fatal {
    pub fn has(&self, source: &str) -> bool {
        self.ended.borrow().iter().any(|s| s == source)
    }
}

/// Before any picture is made small.
pub async fn load(c: &Client) -> Result<()> {
    let mut ended: Vec<String> = c.store.meta(ENDED).await?.unwrap_or_default();
    if let Some(now) = c.store.meta::<String>(NOW).await? {
        aza_rt::warn!("a picture ended the app as it was made small");
        ended.retain(|s| *s != now);
        ended.push(now);
        let over = ended.len().saturating_sub(MOST);
        ended.drain(..over);
        let mut b = crate::store::Batch::default();
        b.meta(ENDED, &ended)?;
        b.del_meta(NOW);
        c.store.commit(b, true).await?;
    }
    *c.fatal.ended.borrow_mut() = ended;
    Ok(())
}

pub(crate) async fn mark(store: &Store, source: Option<&str>) -> Result<()> {
    let mut b = crate::store::Batch::default();
    match source {
        Some(s) => b.meta(NOW, &s)?,
        None => b.del_meta(NOW),
    }
    // Only the process may end, not the system: what it wrote is there without waiting for the disk.
    store.commit(b, false).await
}

/// The account closes, and the app may be ended while it's away: that says nothing about the picture it was at.
#[cfg(not(target_arch = "wasm32"))]
pub async fn closing(c: &crate::client::Inner) {
    // One that has its turn was stopped with everything else, and won't take its mark away.
    if c.store.meta::<String>(NOW).await.is_ok_and(|m| m.is_some()) {
        let _ = mark(&c.store, None).await;
    }
}

/// Goes through some of the pages that have pictures without a small one. Answers whether there
/// are more that can be had now.
pub async fn some(c: &Client, open: Option<String>, left: &mut Left) -> Result<bool> {
    let server = c.me.split_once(':').map(|(_, s)| s).unwrap_or_default();
    some_of(&c.store, open, left, allowed(), server, || c.stopped.get(), async |source| one(c, &source).await).await
}

async fn some_of(store: &Store, open: Option<String>, left: &mut Left, on: Allowed, server: &str, stopped: impl Fn() -> bool, fetch: impl AsyncFn(String) -> Result<Vec<u8>>) -> Result<bool> {
    if left.on != Some(on) {
        *left = Left { on: Some(on), pages: vec![] };
    }
    if on == Allowed::Nothing {
        return Ok(false);
    }
    let pages = store.unpictured(open, left.pages.clone(), PAGES).await?;
    let more = pages.len() == PAGES;
    for page in pages {
        let now: Vec<String> = page.missing.iter().filter(|source| (on == Allowed::All || !is_whole(source)) && is_at(source, server)).cloned().collect();
        let mut done = now.len() == page.missing.len();
        let mut got = Vec::with_capacity(now.len());
        let mut all = futures_util::stream::iter(now)
            .map(|source| async { (fetch(source.clone()).await, source) })
            .buffer_unordered(AT_ONCE);
        while let Some((bytes, source)) = all.next().await {
            match bytes {
                Ok(bytes) => got.push((source, bytes)),
                // It fails at this one: the others don't wait for it. (502 to 504 is a server that's away.)
                Err(e) if e.status() == Some(500) => done = false,
                Err(e) => return Err(e),
            }
            if stopped() {
                return Ok(false);
            }
        }
        drop(all);
        if !done {
            left.pages.push(page.id.clone());
        }
        if done || !got.is_empty() {
            store.pictured(page, got, done).await?;
        }
        #[cfg(target_arch = "wasm32")]
        crate::rt::background().await;
    }
    Ok(more)
}

/// Encrypted, so the server can't make a small one.
fn is_whole(source: &str) -> bool {
    source.contains("\"file\"")
}

/// Kept by our own server. One of another's would have ours download the original and keep it,
/// for good: that's for pictures someone looks at.
fn is_at(source: &str, server: &str) -> bool {
    let Some((_, rest)) = source.split_once("mxc://") else { return true };
    rest.split_once('/').is_some_and(|(at, _)| at == server)
}

/// A picture made small; empty when there is none to be had, which isn't asked again.
pub(crate) async fn one(c: &Client, source: &str) -> Result<Vec<u8>> {
    if c.fatal.has(source) {
        return Ok(vec![]);
    }
    let bytes = match media::small(c, source, SIDE).await {
        Ok(bytes) => bytes,
        Err(e) if matches!(e.status(), Some(400..=404 | 410 | 413 | 415 | 501)) || matches!(e, Error::Invalid(_) | Error::Crypto(_)) => return Ok(vec![]),
        Err(e) => return Err(e),
    };
    let Some(shrink) = SHRINK.get().cloned() else {
        return Ok(if bytes.len() <= LARGEST { bytes.to_vec() } else { vec![] });
    };
    let _turn = c.fatal.turn.lock().await;
    mark(&c.store, Some(source)).await?;
    #[cfg(not(target_arch = "wasm32"))]
    let small = tokio::task::spawn_blocking(move || shrink.shrink(&bytes)).await.ok().flatten();
    #[cfg(target_arch = "wasm32")]
    let small = shrink.shrink(&bytes);
    mark(&c.store, None).await?;
    Ok(small.unwrap_or_default())
}

#[cfg(all(test, not(target_arch = "wasm32")))]
mod tests {
    use super::*;
    use crate::model::EvRecord;
    use crate::store::Batch;
    use serde_json::json;
    use std::cell::RefCell;

    /// A chat of 32 pages, each with a picture the server can make small, one that's encrypted and one of another server's.
    async fn chat(name: &str) -> (Store, String) {
        let dir = std::env::temp_dir().join(format!("chat-pictures-{name}-{}", std::process::id())).to_str().unwrap().to_owned();
        let _ = std::fs::remove_dir_all(&dir);
        let s = Store::open(&dir, &[0; 32]).await.unwrap();
        let mut b = Batch::default();
        for seq in 0..32 * 256_i64 {
            let info = json!({ "w": 10, "h": 10 });
            let content = match seq % 256 {
                5 => json!({ "msgtype": "m.image", "body": "c.jpg", "url": format!("mxc://elsewhere.org/{seq}"), "info": info }),
                7 => json!({ "msgtype": "m.image", "body": "a.jpg", "url": format!("mxc://x/open{seq}"), "info": info }),
                9 => json!({ "msgtype": "m.image", "body": "b.jpg", "file": { "url": format!("mxc://x/secret{seq}"), "iv": "x", "hashes": {}, "key": {}, "v": "v2" }, "info": info }),
                _ => json!({ "msgtype": "m.text", "body": "hi" }),
            };
            let raw = json!({ "event_id": format!("${seq}"), "type": "m.room.message", "sender": "@a:x", "origin_server_ts": 1_700_000_000_000_i64 + seq * 1000, "content": content }).to_string();
            b.event("!a:x", &EvRecord { seq, raw, clear: None, shield: None, utd: None, txn: None, redacted_by: None }).unwrap();
        }
        s.commit(b, false).await.unwrap();
        while !s.index("@a:x", None, 8, true).await.unwrap().is_empty() {}
        (s, dir)
    }

    /// Goes on until it says there's no more, and answers what it asked for; `None` when it wouldn't stop.
    async fn all(s: &Store, left: &mut Left, on: Allowed, fails: &str) -> Option<Vec<String>> {
        let asked = RefCell::new(vec![]);
        for _ in 0..256 {
            let more = some_of(s, None, left, on, "x", || false, async |source: String| {
                asked.borrow_mut().push(source.clone());
                if !fails.is_empty() && source.contains(fails) {
                    return Err(Error::Server { status: 500, errcode: String::new(), message: String::new(), retry_after_ms: None, body: serde_json::Value::Null });
                }
                Ok(vec![7])
            }).await.unwrap();
            if !more {
                return Some(asked.into_inner());
            }
        }
        None
    }

    fn run(f: impl AsyncFnOnce()) {
        tokio::runtime::Builder::new_current_thread().enable_all().build().unwrap().block_on(f());
    }

    #[test]
    fn what_only_wifi_may_fetch_is_left_alone_until_there_is_some() {
        run(async || {
            let (s, dir) = chat("wifi").await;
            let mut left = Left::default();
            let small = all(&s, &mut left, Allowed::Small, "").await.expect("it rests");
            assert_eq!(small.len(), 32);
            assert!(small.iter().all(|x| x.contains("open")));
            // Woken by a message, it asks for nothing, and stops at once.
            for _ in 0..4 {
                assert_eq!(all(&s, &mut left, Allowed::Small, "").await.unwrap(), Vec::<String>::new());
            }
            assert_eq!(all(&s, &mut left, Allowed::Nothing, "").await.unwrap(), Vec::<String>::new());
            let rest = all(&s, &mut left, Allowed::All, "").await.expect("it rests");
            assert_eq!(rest.len(), 32);
            assert!(rest.iter().all(|x| x.contains("secret")));
            // Another server's are never fetched ahead.
            assert!(all(&s, &mut Left::default(), Allowed::All, "").await.unwrap().is_empty());
            s.close();
            std::fs::remove_dir_all(dir).unwrap();
        });
    }

    #[test]
    fn one_the_server_fails_at_keeps_no_other_waiting() {
        run(async || {
            let (s, dir) = chat("fails").await;
            let mut left = Left::default();
            assert_eq!(all(&s, &mut left, Allowed::All, "secret").await.expect("it rests").len(), 64);
            assert!(all(&s, &mut left, Allowed::All, "secret").await.unwrap().is_empty());
            s.close();
            std::fs::remove_dir_all(dir).unwrap();
        });
    }

    #[test]
    fn another_connection_wakes_it() {
        allow(Allowed::All);
        let mut same = changed();
        allow(Allowed::All);
        assert_eq!(same.try_recv(), Ok(None));
        allow(Allowed::Small);
        assert_eq!(same.try_recv(), Ok(Some(())));
        allow(Allowed::All);
    }
}
