//! Chat's Matrix engine, for the browser (wasm, `web`) and the iPhone (native, `capi`).
//!
//! Signing in happens before there's a client (`discover`, `start_oauth`/`finish_oauth` or
//! `login_password`); `open` then opens the account's store and starts syncing. From there every
//! request is `call(method, json)`, or `list(method, json)` when the answer is a list, and
//! whatever a screen watches is a `live::Feed`. The two bindings are thin: everything is here and
//! below.

#![allow(clippy::too_many_arguments)]

mod api;
#[cfg(not(target_arch = "wasm32"))]
mod arriving;
mod auth;
mod blurhash;
mod client;
mod crypto;
mod error;
mod history;
mod live;
mod markdown;
mod media;
mod model;
mod notification;
mod ops;
mod pages;
mod presence;
mod optimistic;
mod room;
mod rows;
mod rt;
mod search;
mod store;
mod sync;
mod timeline;

#[cfg(feature = "oracle")]
pub mod oracle;
#[cfg(feature = "oracle")]
mod oracle_keys;
#[cfg(feature = "oracle")]
mod oracle_machine;
#[cfg(not(target_arch = "wasm32"))]
pub mod capi;
#[cfg(target_arch = "wasm32")]
mod web;

mod account;
mod directory;
mod runtime;
mod signin;
#[cfg(not(target_arch = "wasm32"))]
pub use account::shut;
pub use account::{close, logout, open, session_ended, use_origin, wake};
#[cfg(target_arch = "wasm32")]
pub use signin::new_session_user;
#[cfg(not(target_arch = "wasm32"))]
pub use signin::{accepted, login_password_on, start_oauth_on};
pub use signin::{abort_oauth, discover, finish_oauth, login_password, start_oauth};

use crate::client::Client;
use crate::error::{Error, Result};
use serde_json::Value;

pub fn version() -> &'static str {
    env!("CARGO_PKG_VERSION")
}

pub async fn delete_stores(prefix: &str) -> Result<()> {
    rt::delete_account(prefix).await.map_err(Error::Store)
}

fn argument(arg: &str) -> Result<Value> {
    Ok(if arg.is_empty() { Value::Null } else { serde_json::from_str(arg)? })
}

pub async fn call(c: &Client, method: &str, arg: &str) -> Result<String> {
    Ok(ops::call(c, method, argument(arg)?).await?.to_string())
}

pub async fn list(c: &Client, method: &str, arg: &str, js: bool) -> Result<Vec<u8>> {
    ops::list(c, method, argument(arg)?, js).await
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
mod keeping;
#[cfg(all(test, not(target_arch = "wasm32")))]
mod perf;
