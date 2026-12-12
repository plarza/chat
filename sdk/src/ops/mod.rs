//! Every request of the UI (`Api` in protocol.ts), by name, and the topics it subscribes to.

mod account;
mod crypto;
mod messages;
mod notifications;
mod rooms;
mod topics;
mod widget;

use std::collections::BTreeSet;

use serde_json::Value;

use crate::client::Client;
use crate::error::{Error, Result};

pub use messages::send_attachment;
pub use topics::{preview, subscribe, unsubscribe};
pub use widget::widget_json;

pub async fn call(c: &Client, method: &str, a: Value) -> Result<Value> {
    // The iPhone's notification extension: a push's message in words.
    if method == "notification" {
        return crate::notification::describe(c, s(&a, "roomId")?, s(&a, "eventId")?, a["catchUp"].as_bool().unwrap_or(false)).await;
    }
    if let Some(v) = account::call(c, method, &a).await? {
        return Ok(v);
    }
    if let Some(v) = crypto::call(c, method, &a).await? {
        return Ok(v);
    }
    if let Some(v) = rooms::call(c, method, &a).await? {
        return Ok(v);
    }
    if let Some(v) = messages::call(c, method, &a).await? {
        return Ok(v);
    }
    if let Some(v) = notifications::call(c, method, &a).await? {
        return Ok(v);
    }
    if let Some(v) = widget::call(c, method, &a).await? {
        return Ok(v);
    }
    Err(Error::invalid(format!("Unknown method {method}")))
}

pub(super) fn s<'a>(a: &'a Value, k: &str) -> Result<&'a str> {
    a.get(k).and_then(Value::as_str).ok_or_else(|| Error::invalid(format!("Missing {k}")))
}

pub(super) fn opt<'a>(a: &'a Value, k: &str) -> Option<&'a str> {
    a.get(k).and_then(Value::as_str).filter(|s| !s.is_empty())
}

pub(super) fn changed(c: &Client, room: &str) {
    let mut set = BTreeSet::new();
    set.insert(room.to_owned());
    c.refresh(&set);
}

pub(super) fn privacy(c: &Client) -> Value {
    c.account_data("network.aza.chat.privacy").unwrap_or(Value::Null)
}
