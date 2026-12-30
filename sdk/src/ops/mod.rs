//! Every request of the screens, by name.

mod account;
mod crypto;
mod messages;
mod notifications;
mod rooms;
pub mod topics;
mod widget;

use std::collections::BTreeSet;

use serde_json::Value;

use crate::client::Client;
use crate::error::{Error, Result};
use crate::rows;

pub use messages::send_attachment;
pub use widget::widget_json;

/// Overwrites every text in it: a password, a recovery key.
pub fn wipe(v: &mut Value) {
    match v {
        Value::String(s) => zeroize::Zeroize::zeroize(s),
        Value::Array(all) => all.iter_mut().for_each(wipe),
        Value::Object(all) => all.values_mut().for_each(wipe),
        _ => {}
    }
}

pub async fn call(c: &Client, method: &str, a: Value) -> Result<Value> {
    if matches!(method, "recover" | "enableRecovery" | "confirmIdentityReset") {
        let mut a = a;
        let out = crypto::call(c, method, &a).await;
        wipe(&mut a);
        return Ok(out?.unwrap_or(Value::Null));
    }
    // The iPhone's notification extension: a push's message in words.
    if method == "notification" {
        return crate::notification::describe(c, s(&a, "roomId")?, s(&a, "eventId")?).await;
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

/// A request whose answer is a list, as rows (`rows`).
pub async fn list(c: &Client, method: &str, a: Value, js: bool) -> Result<Vec<u8>> {
    let id = || a.as_str().ok_or_else(|| Error::invalid("Missing the chat"));
    let at = |k: &str| -> Option<Vec<i64>> { Some(a[k].as_array()?.iter().filter_map(Value::as_i64).collect()) };
    let changes = match method {
        // A chat's pages (`store::pages`): which there are, and some of them whole.
        "pageTable" => return Ok(c.pages.reader.table(s(&a, "roomId")?.to_owned(), a["below"].as_i64().unwrap_or(0), at("only"), js).await?),
        "pages" => return Ok(c.pages.reader.pages(s(&a, "roomId")?.to_owned(), at("at").unwrap_or_default(), js).await?),
        "searchPage" => crate::search::search(c, serde_json::from_value(a)?, js).await?,
        "members" => vec![rows::whole(&crate::room::members::members(c, id()?).await?, js)],
        "roomPreview" => vec![rows::whole(&topics::preview(c, id()?).await?.iter().map(|r| (**r).clone()).collect::<Vec<_>>(), js)],
        "spaceChildren" => vec![rows::whole(&crate::room::spaces::hierarchy(c, id()?).await?, js)],
        "leftRooms" => vec![rows::whole(&rooms::left(c), js)],
        "searchUsers" => vec![rows::whole(&rooms::users(c, &a).await?, js)],
        _ => return Err(Error::invalid(format!("Unknown list {method}"))),
    };
    Ok(rows::encode(changes, true, js))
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

#[cfg(test)]
#[test]
fn nothing_of_a_secret_is_left() {
    let mut v = serde_json::json!({ "password": "hunter2", "in": ["a key", { "deep": "EsTc" }], "n": 1 });
    wipe(&mut v);
    assert_eq!(v, serde_json::json!({ "password": "", "in": ["", { "deep": "" }], "n": 1 }));
}
