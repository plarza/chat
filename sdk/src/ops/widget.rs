//! What a call widget needs: room state and events as it reads them, and sending at once.

use serde_json::{Value, json};

use super::{opt, s};
use crate::client::Client;
use crate::error::{Error, Result};
use crate::api;
use crate::timeline::send;


pub(super) async fn call(c: &Client, method: &str, a: &Value) -> Result<Option<Value>> {
    let _me = c.me.clone();
    Ok(Some(match method {
        "watchRoom" => {
            c.watched.borrow_mut().insert(a.as_str().unwrap_or_default().to_owned());
            Value::Null
        }
        "unwatchRoom" => {
            c.watched.borrow_mut().remove(a.as_str().unwrap_or_default());
            Value::Null
        }
        "roomState" => {
            let room = s(a, "roomId")?;
            let kind = s(a, "type")?;
            let key = opt(a, "stateKey");
            Value::Array(
                c.with_room(room, |r| {
                    r.rec.state.get(kind).into_iter().flat_map(|m| m.iter()).filter(|(k, _)| key.is_none_or(|x| x == k.as_str())).filter_map(|(_, raw)| {
                        let mut v: Value = serde_json::from_str(raw).ok()?;
                        v["room_id"] = room.into();
                        Some(v)
                    }).collect()
                })
                .unwrap_or_default(),
            )
        }
        "roomEvents" => {
            let room = s(a, "roomId")?;
            let kind = s(a, "type")?;
            let limit = a["limit"].as_u64().unwrap_or(50) as usize;
            let _lease = c.ensure_loaded(room).await?;
            Value::Array(c.with_room(room, |r| r.events().iter().rev().filter(|e| e.kind == kind && !e.is_state()).take(limit).map(|e| widget_json(room, e)).collect()).unwrap_or_default())
        }
        "sendRaw" => send_raw(c, a).await?,
        "sendToDevice" => {
            send_to_device(c, a).await?;
            Value::Null
        }
        _ => return Ok(None),
    }))
}

/// An event as a widget reads it: decrypted, with its room.
pub fn widget_json(room: &str, e: &crate::model::Event) -> Value {
    let mut v: Value = serde_json::from_str(&e.rec.raw).unwrap_or(Value::Null);
    if let Some(clear) = &e.rec.clear
        && let Ok(cv) = serde_json::from_str::<Value>(clear)
    {
        v["type"] = cv["type"].clone();
        v["content"] = cv["content"].clone();
    }
    v["room_id"] = room.into();
    v
}

/// An event sent at once (not queued): a widget wants its id. Optionally delayed (MSC4140) or
/// sticky (MSC4354).
async fn send_raw(c: &Client, a: &Value) -> Result<Value> {
    let room = s(a, "roomId")?;
    let kind = s(a, "type")?;
    let content = a["content"].clone();
    let mut query = Vec::new();
    if let Some(d) = a["delayMs"].as_u64() {
        query.push(format!("org.matrix.msc4140.delay={d}"));
    }
    if let Some(d) = a["stickyMs"].as_u64() {
        query.push(format!("org.matrix.msc4354.sticky_duration_ms={d}"));
    }
    let q = if query.is_empty() { String::new() } else { format!("?{}", query.join("&")) };
    let path = match a.get("stateKey").and_then(Value::as_str) {
        Some(key) => format!("/_matrix/client/v3/rooms/{}/state/{}/{}{q}", api::encode(room), api::encode(kind), api::encode(key)),
        None => {
            let encrypted = c.with_room(room, |r| r.rec.encryption()).flatten().ok_or_else(|| Error::Network("Waiting for the chat".into()))?;
            let (kind, content) = if encrypted { ("m.room.encrypted".to_owned(), crate::crypto::encrypt(c, room, kind, &content).await?) } else { (kind.to_owned(), content) };
            let path = format!("/_matrix/client/v3/rooms/{}/send/{}/{}{q}", api::encode(room), api::encode(&kind), send::new_txn());
            return c.api.put(&path, &content).await;
        }
    };
    c.api.put(&path, &content).await
}

/// To-device messages, encrypted for each device when asked: `messages` is
/// `{ user: { device or "*": content } }`.
async fn send_to_device(c: &Client, a: &Value) -> Result<()> {
    let kind = s(a, "type")?;
    let messages = a["messages"].as_object().ok_or_else(|| Error::invalid("No messages"))?;
    if !a["encrypted"].as_bool().unwrap_or(false) {
        let path = format!("/_matrix/client/v3/sendToDevice/{}/{}", api::encode(kind), send::new_txn());
        c.api.put(&path, &json!({ "messages": messages })).await?;
        return Ok(());
    }
    let users = crate::crypto::user_ids(messages.keys().map(String::as_str));
    c.olm.update_tracked_users(users.iter().map(|u| u.as_ref())).await?;
    crate::crypto::send_outgoing(c).await?;
    if let Some((id, claim)) = c.olm.get_missing_sessions(users.iter().map(|u| u.as_ref())).await? {
        let res: ruma::api::client::keys::claim_keys::v3::Response = c.api.ruma(claim).await?;
        c.olm.mark_request_as_sent(&id, &res).await?;
    }
    // One content for every device it goes to (a widget sends the same keys to all).
    let mut by_content: Vec<(Value, Vec<matrix_sdk_crypto::DeviceData>)> = Vec::new();
    for (user, devices) in messages {
        let Ok(uid) = ruma::UserId::parse(user.as_str()) else { continue };
        let all = c.olm.get_user_devices(&uid, None).await?;
        for (device, content) in devices.as_object().into_iter().flatten() {
            let picked: Vec<matrix_sdk_crypto::DeviceData> = if device == "*" {
                all.devices().map(|d| (*d).clone()).collect()
            } else {
                all.get(device.as_str().into()).map(|d| vec![(*d).clone()]).unwrap_or_default()
            };
            match by_content.iter_mut().find(|(c2, _)| c2 == content) {
                Some((_, list)) => list.extend(picked),
                None => by_content.push((content.clone(), picked)),
            }
        }
    }
    for (content, devices) in by_content {
        let (requests, _withheld) = c.olm.encrypt_content_for_devices(devices, kind, &content, matrix_sdk_crypto::CollectStrategy::AllDevices).await?;
        for r in requests {
            crate::crypto::send_to_device(c, &r).await?;
            c.olm.mark_request_as_sent(&r.txn_id, &ruma::api::client::to_device::send_event_to_device::v3::Response::new()).await?;
        }
    }
    Ok(())
}
