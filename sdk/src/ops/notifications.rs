//! Notification settings: push rules for every room, one room, and keywords.

use serde_json::{Value, json};

use super::s;
use crate::client::Client;
use crate::error::{Error, Result};
use std::collections::BTreeSet;

use crate::api;


pub(super) async fn call(c: &Client, method: &str, a: &Value) -> Result<Option<Value>> {
    let _me = c.me.clone();
    Ok(Some(match method {
        "notificationSettings" => notification_settings(c).await?,
        "setNotificationSetting" => {
            set_notification_setting(c, s(a, "key")?, &a["value"]).await?;
            Value::Null
        }
        "setKeyword" => {
            let kw = s(a, "keyword")?;
            let path = format!("/_matrix/client/v3/pushrules/global/content/{}", api::encode(kw));
            if a["on"].as_bool().unwrap_or(false) {
                c.api.put(&path, &json!({ "pattern": kw, "actions": ["notify", { "set_tweak": "sound", "value": "default" }, { "set_tweak": "highlight" }] })).await?;
            } else {
                c.api.delete(&path).await?;
            }
            refresh_push_rules(c).await;
            Value::Null
        }
        _ => return Ok(None),
    }))
}

async fn refresh_push_rules(c: &Client) {
    if let Ok(v) = c.api.get("/_matrix/client/v3/pushrules/").await {
        c.set_account_data("m.push_rules", v);
        let all: BTreeSet<String> = c.rooms.borrow().keys().cloned().collect();
        c.refresh(&all);
    }
}

/// A room's own push rules, as `set_room_mode` leaves them: set here first, so the mode shows at once.
fn set_room_rules_here(c: &Client, room: &str, mode: &str) {
    let Some(mut rules) = c.account_data("m.push_rules") else { return };
    for kind in ["override", "room"] {
        if let Some(list) = rules["global"][kind].as_array_mut() {
            list.retain(|r| r["rule_id"] != room);
        }
    }
    let rule = match mode {
        "mute" => Some(("override", json!({ "rule_id": room, "default": false, "enabled": true, "conditions": [{ "kind": "event_match", "key": "room_id", "pattern": room }], "actions": [] }))),
        "mentions" => Some(("room", json!({ "rule_id": room, "default": false, "enabled": true, "actions": [] }))),
        "all" => Some(("room", json!({ "rule_id": room, "default": false, "enabled": true, "actions": ["notify", { "set_tweak": "sound", "value": "default" }] }))),
        _ => None,
    };
    if let Some((kind, r)) = rule {
        if !rules["global"][kind].is_array() {
            rules["global"][kind] = json!([]);
        }
        if let Some(list) = rules["global"][kind].as_array_mut() {
            list.insert(0, r);
        }
    }
    c.set_account_data("m.push_rules", rules);
    c.refresh(&BTreeSet::from([room.to_owned()]));
}

pub(super) async fn set_room_mode(c: &Client, room: &str, mode: &str) -> Result<()> {
    set_room_rules_here(c, room, mode);
    // The server's rules after, whatever happened: what it holds is what shows.
    let out = send_room_mode(c, room, mode).await;
    refresh_push_rules(c).await;
    out
}

async fn send_room_mode(c: &Client, room: &str, mode: &str) -> Result<()> {
    let enc = api::encode(room);
    let _ = c.api.delete(&format!("/_matrix/client/v3/pushrules/global/override/{enc}")).await;
    let _ = c.api.delete(&format!("/_matrix/client/v3/pushrules/global/room/{enc}")).await;
    match mode {
        "mute" => {
            c.api.put(&format!("/_matrix/client/v3/pushrules/global/override/{enc}"), &json!({ "conditions": [{ "kind": "event_match", "key": "room_id", "pattern": room }], "actions": [] })).await?;
        }
        "mentions" => {
            c.api.put(&format!("/_matrix/client/v3/pushrules/global/room/{enc}"), &json!({ "actions": [] })).await?;
        }
        "all" => {
            c.api.put(&format!("/_matrix/client/v3/pushrules/global/room/{enc}"), &json!({ "actions": ["notify", { "set_tweak": "sound", "value": "default" }] })).await?;
        }
        _ => {}
    }
    Ok(())
}

fn rule<'a>(rules: &'a Value, kind: &str, id: &str) -> Option<&'a Value> {
    rules["global"][kind].as_array()?.iter().find(|r| r["rule_id"] == id)
}

fn default_mode(rules: &Value, id: &str) -> &'static str {
    match rule(rules, "underride", id) {
        Some(r) if r["enabled"] != false && r["actions"].as_array().is_some_and(|a| a.iter().any(|x| x == "notify")) => "all",
        _ => "mentions",
    }
}

async fn notification_settings(c: &Client) -> Result<Value> {
    // The rules sync brought, at once; fetched only when there are none yet.
    let rules = match c.account_data("m.push_rules") {
        Some(r) if r["global"].is_object() => r,
        _ => {
            let r = c.api.get("/_matrix/client/v3/pushrules/").await?;
            c.set_account_data("m.push_rules", r.clone());
            r
        }
    };
    let enabled = |kind: &str, id: &str| rule(&rules, kind, id).is_some_and(|r| r["enabled"] != false && r["actions"].as_array().is_some_and(|a| a.iter().any(|x| x == "notify")));
    let keywords: Vec<Value> = rules["global"]["content"].as_array().into_iter().flatten().filter(|r| r["default"] != true && r["pattern"].is_string()).map(|r| r["pattern"].clone()).collect();
    Ok(json!({
        "groups": default_mode(&rules, ".m.rule.message"),
        "dms": default_mode(&rules, ".m.rule.room_one_to_one"),
        "userMention": enabled("override", ".m.rule.is_user_mention"),
        "roomMention": enabled("override", ".m.rule.is_room_mention"),
        "invites": enabled("override", ".m.rule.invite_for_me"),
        "calls": enabled("underride", ".m.rule.call"),
        "keywords": keywords,
    }))
}

async fn set_notification_setting(c: &Client, key: &str, value: &Value) -> Result<()> {
    let base = "/_matrix/client/v3/pushrules/global";
    let set_enabled = |kind: &'static str, id: &'static str, on: bool| {
        let c = c.clone();
        async move { c.api.put(&format!("{base}/{kind}/{id}/enabled"), &json!({ "enabled": on })).await.map(|_| ()) }
    };
    match key {
        "groups" | "dms" => {
            let mode = value.as_str().unwrap_or("all");
            let ids: &[&str] = if key == "dms" { &[".m.rule.room_one_to_one", ".m.rule.encrypted_room_one_to_one"] } else { &[".m.rule.message", ".m.rule.encrypted"] };
            for id in ids {
                let actions = if mode == "all" { json!(["notify", { "set_tweak": "sound", "value": "default" }]) } else { json!([]) };
                c.api.put(&format!("{base}/underride/{id}/actions"), &json!({ "actions": actions })).await?;
                c.api.put(&format!("{base}/underride/{id}/enabled"), &json!({ "enabled": true })).await?;
            }
        }
        "userMention" => {
            let on = value.as_bool().unwrap_or(true);
            set_enabled("override", ".m.rule.is_user_mention", on).await?;
            let _ = set_enabled("override", ".m.rule.contains_display_name", on).await;
            let _ = set_enabled("content", ".m.rule.contains_user_name", on).await;
        }
        "roomMention" => {
            let on = value.as_bool().unwrap_or(true);
            set_enabled("override", ".m.rule.is_room_mention", on).await?;
            let _ = set_enabled("override", ".m.rule.roomnotif", on).await;
        }
        "invites" => set_enabled("override", ".m.rule.invite_for_me", value.as_bool().unwrap_or(true)).await?,
        "calls" => set_enabled("underride", ".m.rule.call", value.as_bool().unwrap_or(true)).await?,
        _ => return Err(Error::invalid(format!("Unknown setting {key}"))),
    }
    refresh_push_rules(c).await;
    Ok(())
}
