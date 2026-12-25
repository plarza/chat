//! A small one of every picture in every chat, on the device for good, so that scrolling back
//! years shows photos and not their blurs. Fetched once the messages are in, newest first
//! across all chats and the open one before the others; what's shown large is fetched when it's
//! looked at, as ever.

use std::sync::{Arc, OnceLock, RwLock};

use futures_util::StreamExt;

use crate::client::Client;
use crate::error::{Error, Result};
use crate::media;

/// The longest side asked of the server, and kept. A photo of that size is some 9 KB.
pub const SIDE: u32 = 256;
/// Fetched at once.
const AT_ONCE: usize = 8;
/// Pages gone through between two looks at which chat is open, and at what else is to be done.
const PAGES: usize = 4;
/// The most a picture may take where nothing can make it small.
const LARGEST: usize = 64 * 1024;

/// Makes a picture small: a JPEG [`SIDE`] long, or nothing if it isn't one. On any thread.
pub trait Shrink: Send + Sync {
    fn shrink(&self, bytes: &[u8]) -> Option<Vec<u8>>;
}

static SHRINK: OnceLock<Arc<dyn Shrink>> = OnceLock::new();

pub fn shrink_with(s: Arc<dyn Shrink>) {
    let _ = SHRINK.set(s);
}

/// What may be fetched now: on a connection that costs money, nothing that's only there whole.
#[derive(Clone, Copy, Default, PartialEq)]
pub enum Allowed {
    Nothing,
    Small,
    #[default]
    All,
}

static ALLOWED: RwLock<Allowed> = RwLock::new(Allowed::All);

pub fn allow(a: Allowed) {
    if let Ok(mut now) = ALLOWED.write() {
        *now = a;
    }
}

fn allowed() -> Allowed {
    ALLOWED.read().map(|a| *a).unwrap_or_default()
}

/// Goes through some of the pages that have pictures without a small one. Answers whether there
/// are more.
pub async fn some(c: &Client, open: Option<String>) -> Result<bool> {
    if allowed() == Allowed::Nothing {
        return Ok(false);
    }
    let pages = c.store.unpictured(open, PAGES).await?;
    let more = pages.len() == PAGES;
    for page in pages {
        let whole = page.missing.iter().any(|source| is_whole(source));
        if whole && allowed() != Allowed::All {
            continue;
        }
        let mut got = Vec::with_capacity(page.missing.len());
        let mut all = futures_util::stream::iter(page.missing.clone())
            .map(|source| async move { (one(c, &source).await, source) })
            .buffer_unordered(AT_ONCE);
        while let Some((bytes, source)) = all.next().await {
            got.push((source, bytes?));
            if c.stopped.get() {
                return Ok(false);
            }
        }
        c.store.pictured(page, got).await?;
        #[cfg(target_arch = "wasm32")]
        crate::rt::background().await;
    }
    Ok(more)
}

/// Encrypted, so the server can't make a small one.
fn is_whole(source: &str) -> bool {
    source.contains("\"file\"")
}

/// A picture made small; empty when there is none to be had, which isn't asked again.
async fn one(c: &Client, source: &str) -> Result<Vec<u8>> {
    let bytes = match media::small(c, source, SIDE).await {
        Ok(bytes) => bytes,
        Err(e) if matches!(e.status(), Some(400..=404 | 410 | 413 | 415 | 501)) || matches!(e, Error::Invalid(_) | Error::Crypto(_)) => return Ok(vec![]),
        Err(e) => return Err(e),
    };
    let Some(shrink) = SHRINK.get().cloned() else {
        return Ok(if bytes.len() <= LARGEST { bytes.to_vec() } else { vec![] });
    };
    #[cfg(not(target_arch = "wasm32"))]
    let small = tokio::task::spawn_blocking(move || shrink.shrink(&bytes)).await.ok().flatten();
    #[cfg(target_arch = "wasm32")]
    let small = shrink.shrink(&bytes);
    Ok(small.unwrap_or_default())
}
