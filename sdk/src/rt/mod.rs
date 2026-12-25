//! What the engine needs from where it runs: HTTP, where its stores are, timers and the clock.
//!
//! The browser's (`web`) is a few lines of JavaScript each; the iPhone's (`native`) is one engine
//! thread with tokio, reqwest and SQLite. The engine above sees the same functions either way, and
//! everything it does stays on one thread, so it shares state with `Rc` and `RefCell`.

use std::rc::Rc;

use aza_store::rusqlite;

#[cfg(target_arch = "wasm32")]
mod web;
#[cfg(target_arch = "wasm32")]
pub use web::*;

#[cfg(not(target_arch = "wasm32"))]
mod native;
#[cfg(not(target_arch = "wasm32"))]
pub use native::*;

/// An HTTP answer: the status, the few headers the engine reads, and the body.
#[derive(Debug)]
pub struct HttpResponse {
    pub status: u16,
    pub headers: Vec<(String, String)>,
    pub body: Vec<u8>,
}

impl HttpResponse {
    pub fn header(&self, name: &str) -> Option<&str> {
        self.headers.iter().find(|(n, _)| n == name).map(|(_, v)| v.as_str())
    }
}

/// What a store's own thread can be given. In a browser there is only one thread.
#[cfg(not(target_arch = "wasm32"))]
pub trait Job: Send + 'static {}
#[cfg(not(target_arch = "wasm32"))]
impl<T: Send + 'static> Job for T {}
#[cfg(target_arch = "wasm32")]
pub trait Job: 'static {}
#[cfg(target_arch = "wasm32")]
impl<T: 'static> Job for T {}

/// The old store's key (`store::old`), before anything else touches it. Nothing there: `None`.
fn old_opened(c: rusqlite::Connection, key: &[u8; 32]) -> rusqlite::Result<Option<rusqlite::Connection>> {
    let hex: String = key.iter().map(|b| format!("{b:02x}")).collect();
    c.execute_batch(&format!("PRAGMA key = \"x'{hex}'\"; PRAGMA cipher_memory_security = OFF; PRAGMA cache_size = -2048;"))?;
    let made = c.query_row("SELECT count(*) FROM sqlite_schema WHERE name IN ('meta', 'rooms', 'events', 'media')", [], |r| r.get::<_, i64>(0))? == 4;
    Ok(made.then_some(c))
}

/// An upload's progress: the bytes sent so far.
pub type Progress = Rc<dyn Fn(u64)>;
