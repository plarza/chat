//! What the engine needs from where it runs: HTTP, a store, timers, the clock and a log.
//!
//! The browser's (`web`) is a few lines of JavaScript each; the iPhone's (`native`) is one engine
//! thread with tokio, reqwest and SQLite. The engine above sees the same functions either way, and
//! everything it does stays on one thread, so it shares state with `Rc` and `RefCell`.

use std::rc::Rc;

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

/// A key in the store: a name, or a room's event by its sequence number.
#[derive(Debug, Clone)]
pub enum Key {
    Str(String),
    Ev(String, i64),
}

/// A write to make with others, atomically.
pub enum Op {
    Put(&'static str, Key, Vec<u8>),
    Delete(&'static str, Key),
    DeleteRange(&'static str, Key, Key),
}

/// How everything the UI watches leaves the engine: `(topic, kind, json)`.
pub type Emitter = Box<dyn Fn(&str, &str, &str)>;

/// An upload's progress: the bytes sent so far.
pub type Progress = Rc<dyn Fn(u64)>;
