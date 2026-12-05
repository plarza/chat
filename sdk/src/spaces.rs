//! Spaces: the joined ones as a tree (each with everything below it), their hierarchies from
//! the server, and putting rooms in and out of them.

use std::collections::{BTreeMap, BTreeSet};

use serde_json::{Value, json};

use crate::client::{Client, Inner};
use crate::error::{Error, Result};
use crate::members::Power;
use crate::model::Membership;
use crate::{api, room};

/// A space's children, in their order: (room id, order string).
fn children(c: &Inner, space: &str) -> Vec<String> {
    c.with_room(space, |r| {
        let mut kids: Vec<(String, String, String)> = r
            .rec
            .state
            .get("m.space.child")
            .into_iter()
            .flat_map(|m| m.iter())
            .filter_map(|(k, raw)| {
                let e: Value = serde_json::from_str(raw).ok()?;
                let via = e["content"]["via"].as_array()?;
                if via.is_empty() {
                    return None;
                }
                let order = e["content"]["order"].as_str().unwrap_or("\u{ffff}").to_owned();
                Some((k.clone(), order, e["origin_server_ts"].to_string()))
            })
            .collect();
        kids.sort_by(|a, b| a.1.cmp(&b.1).then_with(|| a.2.cmp(&b.2)).then_with(|| a.0.cmp(&b.0)));
        kids.into_iter().map(|k| k.0).collect()
    })
    .unwrap_or_default()
}

pub fn list(c: &Inner) -> Value {
    let rooms = c.rooms.borrow();
    let joined: BTreeSet<String> = rooms.values().filter(|r| r.rec.membership == Membership::Joined && r.rec.is_space()).map(|r| r.rec.id.clone()).collect();
    drop(rooms);
    let mut kids: BTreeMap<String, Vec<String>> = BTreeMap::new();
    let mut has_parent: BTreeSet<String> = BTreeSet::new();
    for s in &joined {
        let k = children(c, s);
        for child in &k {
            if joined.contains(child) && child != s {
                has_parent.insert(child.clone());
            }
        }
        kids.insert(s.clone(), k);
    }
    let order_of = |id: &str| -> String {
        c.with_room(id, |r| r.rec.account_data.get("m.space_order").or_else(|| r.rec.account_data.get("org.matrix.msc3230.space_order")).and_then(|o| o["order"].as_str().map(str::to_owned)))
            .flatten()
            .unwrap_or_else(|| "\u{ffff}".into())
    };
    let mut top: Vec<String> = joined.iter().filter(|s| !has_parent.contains(*s)).cloned().collect();
    top.sort_by(|a, b| order_of(a).cmp(&order_of(b)).then_with(|| a.cmp(b)));
    let mut out = Vec::new();
    fn descend(id: &str, kids: &BTreeMap<String, Vec<String>>, seen: &mut BTreeSet<String>, all: &mut Vec<String>) {
        for k in kids.get(id).into_iter().flatten() {
            if seen.insert(k.clone()) {
                all.push(k.clone());
                descend(k, kids, seen, all);
            }
        }
    }
    fn walk(c: &Inner, id: &str, level: u32, kids: &BTreeMap<String, Vec<String>>, joined: &BTreeSet<String>, path: &mut Vec<String>, out: &mut Vec<Value>) {
        if path.iter().any(|p| p == id) {
            return; // a cycle
        }
        let mut seen = BTreeSet::new();
        seen.insert(id.to_owned());
        let mut all = Vec::new();
        descend(id, kids, &mut seen, &mut all);
        let v = c.with_room(id, |r| {
            json!({
                "id": id,
                "name": room::name(&r.rec, &c.me),
                "avatarUrl": r.rec.any_state("m.room.avatar", "").and_then(|a| a["url"].as_str().map(str::to_owned)),
                "topic": r.rec.any_state("m.room.topic", "").and_then(|a| a["topic"].as_str().map(str::to_owned)),
                "level": level,
                "descendants": all,
                "memberCount": r.rec.joined_count,
            })
        });
        if let Some(v) = v {
            out.push(v);
        }
        path.push(id.to_owned());
        for k in kids.get(id).into_iter().flatten() {
            if joined.contains(k) {
                walk(c, k, level + 1, kids, joined, path, out);
            }
        }
        path.pop();
    }
    for t in &top {
        walk(c, t, 0, &kids, &joined, &mut Vec::new(), &mut out);
    }
    Value::Array(out)
}

/// Shows the spaces again if they changed.
pub fn refresh(c: &Client) {
    let next = list(c).to_string();
    if c.spaces_json.borrow().as_deref() == Some(next.as_str()) {
        return;
    }
    *c.spaces_json.borrow_mut() = Some(next.clone());
    c.emit("spaces", "snapshot", &next);
}

/// A space's children, from the server's view of its hierarchy.
pub async fn hierarchy(c: &Client, space: &str) -> Result<Value> {
    let mut out = Vec::new();
    let mut from: Option<String> = None;
    for _ in 0..5 {
        let mut path = format!("/_matrix/client/v1/rooms/{}/hierarchy?max_depth=1&limit=100", api::encode(space));
        if let Some(f) = &from {
            path.push_str(&format!("&from={}", api::encode(f)));
        }
        let v = c.api.get(&path).await?;
        let rooms = v["rooms"].as_array().cloned().unwrap_or_default();
        let vias: BTreeMap<String, Value> = rooms
            .iter()
            .filter(|r| r["room_id"] == space)
            .flat_map(|r| r["children_state"].as_array().cloned().unwrap_or_default())
            .filter_map(|e| Some((e["state_key"].as_str()?.to_owned(), e["content"]["via"].clone())))
            .collect();
        for r in rooms {
            let Some(id) = r["room_id"].as_str() else { continue };
            if id == space {
                continue;
            }
            let joined = c.with_room(id, |x| x.rec.membership == Membership::Joined).unwrap_or(false);
            out.push(json!({
                "id": id,
                "name": r["name"].as_str().or(r["canonical_alias"].as_str()).unwrap_or(id),
                "avatarUrl": r["avatar_url"],
                "topic": r["topic"],
                "isSpace": r["room_type"] == "m.space",
                "memberCount": r["num_joined_members"].as_u64().unwrap_or(0),
                "joined": joined,
                "via": vias.get(id).cloned().unwrap_or(json!([])),
            }));
        }
        from = v["next_batch"].as_str().map(str::to_owned);
        if from.is_none() {
            break;
        }
    }
    Ok(Value::Array(out))
}

fn server_of(id: &str) -> String {
    id.split_once(':').map(|(_, s)| s.to_owned()).unwrap_or_default()
}

pub async fn add(c: &Client, room: &str, space: &str, move_it: bool) -> Result<()> {
    if move_it {
        let parents: Vec<String> = c
            .rooms
            .borrow()
            .values()
            .filter(|r| r.rec.is_space() && r.rec.membership == Membership::Joined && r.rec.id != space)
            .filter(|r| r.rec.state_content("m.space.child", room).is_some_and(|c| c["via"].as_array().is_some_and(|v| !v.is_empty())))
            .map(|r| r.rec.id.clone())
            .collect();
        for p in parents {
            remove(c, room, &p).await?;
        }
    }
    let via = json!({ "via": [server_of(room)] });
    c.api.put(&format!("/_matrix/client/v3/rooms/{}/state/m.space.child/{}", api::encode(space), api::encode(room)), &via).await?;
    // The room names the space back, where we may say so.
    let can = c.with_room(room, |r| Power::of(&r.rec).can_send(&c.me, "m.space.parent", true)).unwrap_or(false);
    if can {
        let _ = c.api.put(&format!("/_matrix/client/v3/rooms/{}/state/m.space.parent/{}", api::encode(room), api::encode(space)), &json!({ "via": [server_of(space)] })).await;
    }
    Ok(())
}

pub async fn remove(c: &Client, room: &str, space: &str) -> Result<()> {
    c.api.put(&format!("/_matrix/client/v3/rooms/{}/state/m.space.child/{}", api::encode(space), api::encode(room)), &json!({})).await?;
    let has_parent = c.with_room(room, |r| r.rec.state_content("m.space.parent", space).is_some_and(|c| c.as_object().is_some_and(|o| !o.is_empty()))).unwrap_or(false);
    if has_parent {
        let _ = c.api.put(&format!("/_matrix/client/v3/rooms/{}/state/m.space.parent/{}", api::encode(room), api::encode(space)), &json!({})).await;
    }
    Ok(())
}

pub fn editable(c: &Client) -> Vec<String> {
    c.rooms
        .borrow()
        .values()
        .filter(|r| r.rec.is_space() && r.rec.membership == Membership::Joined && Power::of(&r.rec).can_send(&c.me, "m.space.child", true))
        .map(|r| r.rec.id.clone())
        .collect()
}

pub fn _e(_: Error) {}
