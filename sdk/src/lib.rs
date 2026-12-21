//! Chat's Matrix engine, for the browser (wasm, `web`) and the iPhone (native, `ffi`).
//!
//! Signing in happens before there's a client (`discover`, `start_oauth`/`finish_oauth` or
//! `login_password`); `open` then opens the account's store and starts syncing. From there every
//! request of the UI is `call(method, json)`, and everything the UI watches arrives through the
//! emitter as `(topic, kind, json)`. The two bindings are thin: everything is here and below.

#![allow(clippy::too_many_arguments)]

mod api;
mod auth;
mod client;
mod crypto;
mod error;
mod history;
mod markdown;
mod media;
mod model;
mod notification;
mod ops;
mod optimistic;
mod room;
mod rt;
mod search;
mod store;
mod sync;
mod timeline;

#[cfg(not(target_arch = "wasm32"))]
pub mod ffi;
#[cfg(target_arch = "wasm32")]
mod web;

#[cfg(not(target_arch = "wasm32"))]
uniffi::setup_scaffolding!();

mod account;
mod directory;
mod runtime;
mod signin;
pub use account::{close, logout, open, session_ended, wake};
pub use signin::{
    abort_oauth, discover, finish_oauth, login_password, new_session_user, start_oauth,
};

use crate::client::Client;
use crate::error::{Error, Result};
use serde_json::Value;

pub fn version() -> &'static str {
    env!("CARGO_PKG_VERSION")
}

pub async fn delete_stores(prefix: &str) -> Result<()> {
    rt::delete_account(prefix).await.map_err(Error::Store)
}

pub async fn call(c: &Client, method: &str, arg: &str) -> Result<String> {
    // A preview consists of already-serialized timeline rows. Preserve those
    // bytes across the binding instead of parsing them back into a JSON tree.
    if method == "roomPreview" {
        return ops::preview(c, &serde_json::from_str::<String>(arg)?).await;
    }
    let input = if arg.is_empty() {
        Value::Null
    } else {
        serde_json::from_str(arg)?
    };
    let output = ops::call(c, method, input).await?;
    Ok(serde_json::to_string(&output)?)
}

pub async fn media(
    c: &Client,
    source: &str,
    size: Option<(u32, u32, bool)>,
    reload: bool,
) -> Result<media::Fetched> {
    media::load(c, source, size, reload).await
}

#[cfg(all(test, not(target_arch = "wasm32")))]
mod perf;
