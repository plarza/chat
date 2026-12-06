//! Joining, leaving, creating and tagging rooms; members, spaces and read state.

use serde_json::{Value, json};

use super::{changed, opt, privacy, s};
use super::notifications::set_room_mode;
use crate::client::Client;
use crate::error::{Error, Result};
use crate::model::Membership;
use crate::room::{members, spaces};
use crate::{api, js, room, sync, timeline};


pub(super) async fn call(c: &Client, method: &str, a: &Value) -> Result<Option<Value>> {
    let me = c.me.clone();
    Ok(Some(match method {
        "joinRoom" => {
            let target = s(a, "idOrAlias")?;
            let via: Vec<String> = a["via"].as_array().map(|v| v.iter().filter_map(|x| x.as_str().map(str::to_owned)).collect()).unwrap_or_default();
            let mut path = format!("/_matrix/client/v3/join/{}", api::encode(target));
            for (k, v) in via.iter().enumerate() {
                path.push_str(if k == 0 { "?" } else { "&" });
                path.push_str(&format!("via={}", api::encode(v)));
            }
            let v = c.api.post(&path, &json!({})).await?;
            let id = v["room_id"].as_str().ok_or_else(|| Error::invalid("No room came back"))?.to_owned();
            ensure_room(c, &id, Membership::Joined);
            sync::wake();
            wait_for_room(c, &id, 5_000).await;
            json!(id)
        }
        "leaveRoom" | "rejectInvite" => {
            let room = a.as_str().unwrap_or_default();
            c.api.post(&format!("/_matrix/client/v3/rooms/{}/leave", api::encode(room)), &json!({})).await?;
            c.with_room_mut(room, |r| {
                r.rec.membership = Membership::Left;
                r.dirty = true;
            });
            changed(c, room);
            Value::Null
        }
        "leftRooms" => Value::Array(
            c.rooms
                .borrow()
                .values()
                .filter(|r| matches!(r.rec.membership, Membership::Left | Membership::Banned))
                .map(|r| json!({ "id": r.rec.id, "name": room::name(&r.rec, &me), "avatarUrl": r.rec.any_state("m.room.avatar", "").and_then(|x| x["url"].as_str().map(str::to_owned)), "isSpace": r.rec.is_space(), "banned": r.rec.membership == Membership::Banned }))
                .collect(),
        ),
        "forgetRoom" => {
            let room = a.as_str().unwrap_or_default().to_owned();
            c.api.post(&format!("/_matrix/client/v3/rooms/{}/forget", api::encode(&room)), &json!({})).await?;
            c.rooms.borrow_mut().remove(&room);
            let mut b = crate::store::Batch::default();
            b.del_room(&room);
            c.store.commit(b, false).await?;
            changed(c, &room);
            Value::Null
        }
        "createRoom" => json!(create_room(c, a).await?),
        "dmRoom" => {
            let user = a.as_str().unwrap_or_default();
            let derived = c.derived();
            let direct = &derived.direct;
            let rooms = c.rooms.borrow();
            json!(direct
                .iter()
                .filter(|(_, u)| *u == user)
                .filter_map(|(r, _)| rooms.get(r))
                .filter(|r| matches!(r.rec.membership, Membership::Joined | Membership::Invited))
                .max_by_key(|r| r.rec.activity)
                .map(|r| r.rec.id.clone()))
        }
        "markRead" => {
            mark_read(c, s(a, "roomId")?, opt(a, "threadRoot"), a["fully"].as_bool().unwrap_or(false)).await?;
            Value::Null
        }
        "setFavourite" | "setLowPriority" => {
            let room = s(a, "roomId")?;
            let (tag, other, on) = if method == "setFavourite" { ("m.favourite", "m.lowpriority", a["favourite"].as_bool().unwrap_or(false)) } else { ("m.lowpriority", "m.favourite", a["lowPriority"].as_bool().unwrap_or(false)) };
            let base = format!("/_matrix/client/v3/user/{}/rooms/{}/tags", api::encode(&me), api::encode(room));
            if on {
                c.api.put(&format!("{base}/{tag}"), &json!({ "order": 0.5 })).await?;
                let _ = c.api.delete(&format!("{base}/{other}")).await;
            } else {
                c.api.delete(&format!("{base}/{tag}")).await?;
            }
            c.with_room_mut(room, |r| {
                let tags = r.rec.account_data.entry("m.tag".into()).or_insert(json!({ "tags": {} }));
                if !tags["tags"].is_object() {
                    tags["tags"] = json!({});
                }
                let t = tags["tags"].as_object_mut().expect("an object");
                if on {
                    t.insert(tag.into(), json!({ "order": 0.5 }));
                    t.remove(other);
                } else {
                    t.remove(tag);
                }
                r.dirty = true;
            });
            changed(c, room);
            Value::Null
        }
        "setMarkedUnread" => {
            let room = s(a, "roomId")?;
            let unread = a["unread"].as_bool().unwrap_or(false);
            set_marked_unread(c, room, unread).await?;
            Value::Null
        }
        "setNotificationMode" => {
            set_room_mode(c, s(a, "roomId")?, s(a, "mode")?).await?;
            Value::Null
        }
        "setRoomName" => {
            c.api.put(&format!("/_matrix/client/v3/rooms/{}/state/m.room.name/", api::encode(s(a, "roomId")?)), &json!({ "name": s(a, "name")? })).await?;
            Value::Null
        }
        "setRoomTopic" => {
            c.api.put(&format!("/_matrix/client/v3/rooms/{}/state/m.room.topic/", api::encode(s(a, "roomId")?)), &json!({ "topic": s(a, "topic")? })).await?;
            Value::Null
        }
        "invite" | "kick" | "ban" => {
            let mut body = json!({ "user_id": s(a, "userId")? });
            if let Some(r) = opt(a, "reason") {
                body["reason"] = r.into();
            }
            c.api.post(&format!("/_matrix/client/v3/rooms/{}/{method}", api::encode(s(a, "roomId")?)), &body).await?;
            Value::Null
        }
        "permissions" => members::permissions(c, a.as_str().unwrap_or_default()),
        "members" => members::members(c, a.as_str().unwrap_or_default()).await?,
        "searchUsers" => {
            let v = c.api.post("/_matrix/client/v3/user_directory/search", &json!({ "search_term": s(a, "term")?, "limit": a["limit"].as_u64().unwrap_or(20) })).await?;
            Value::Array(v["results"].as_array().into_iter().flatten().map(|u| json!({ "userId": u["user_id"], "displayName": u["display_name"], "avatarUrl": u["avatar_url"] })).collect())
        }
        "profile" => {
            let user = a.as_str().unwrap_or_default();
            let v = c.api.get(&format!("/_matrix/client/v3/profile/{}", api::encode(user))).await?;
            json!({ "userId": user, "displayName": v["displayname"], "avatarUrl": v["avatar_url"] })
        }
        "spaceChildren" => spaces::hierarchy(c, a.as_str().unwrap_or_default()).await?,
        "addToSpace" => {
            spaces::add(c, s(a, "roomId")?, s(a, "spaceId")?, a["move"].as_bool().unwrap_or(false)).await?;
            Value::Null
        }
        "removeFromSpace" => {
            spaces::remove(c, s(a, "roomId")?, s(a, "spaceId")?).await?;
            Value::Null
        }
        "editableSpaces" => json!(spaces::editable(c)),
        "permalink" => {
            let room = s(a, "roomId")?;
            let alias = c.with_room(room, |r| r.rec.state_str("m.room.canonical_alias", "", "alias")).flatten();
            let server = room.split_once(':').map(|x| x.1).unwrap_or_default();
            let base = format!("https://matrix.to/#/{}", api::encode(alias.as_deref().unwrap_or(room)));
            json!(match opt(a, "eventId") {
                Some(e) => format!("https://matrix.to/#/{}/{}?via={}", api::encode(room), api::encode(e), api::encode(server)),
                None if alias.is_some() => base,
                None => format!("{base}?via={}", api::encode(server)),
            })
        }
        _ => return Ok(None),
    }))
}

async fn wait_for_room(c: &Client, room: &str, ms: u64) {
    let until = js::now_ms() + ms;
    while js::now_ms() < until {
        if c.with_room(room, |r| r.rec.membership == Membership::Joined && !r.rec.state.is_empty()).unwrap_or(false) {
            return;
        }
        js::sleep(100).await;
    }
}

pub fn ensure_room(c: &Client, id: &str, m: Membership) {
    if !c.room_exists(id) {
        let rec = crate::model::RoomRecord { id: id.to_owned(), membership: m, ..Default::default() };
        c.rooms.borrow_mut().insert(id.to_owned(), crate::client::RoomState::new(rec));
    }
    c.with_room_mut(id, |r| {
        r.rec.membership = m;
        r.dirty = true;
    });
}

async fn create_room(c: &Client, a: &Value) -> Result<String> {
    let public = a["isPublic"].as_bool().unwrap_or(false);
    let is_dm = a["isDm"].as_bool().unwrap_or(false);
    let space = a["isSpace"].as_bool().unwrap_or(false);
    let invite: Vec<String> = a["invite"].as_array().map(|v| v.iter().filter_map(|x| x.as_str().map(str::to_owned)).collect()).unwrap_or_default();
    let mut body = json!({
        "preset": if public { "public_chat" } else if is_dm { "trusted_private_chat" } else { "private_chat" },
        "visibility": if public { "public" } else { "private" },
        "invite": invite,
        "is_direct": is_dm,
    });
    if let Some(n) = opt(a, "name") {
        body["name"] = n.into();
    }
    if let Some(t) = opt(a, "topic") {
        body["topic"] = t.into();
    }
    let mut initial = vec![];
    if a["encrypted"].as_bool().unwrap_or(false) && !space {
        initial.push(json!({ "type": "m.room.encryption", "state_key": "", "content": { "algorithm": "m.megolm.v1.aes-sha2" } }));
    }
    if let Some(sp) = opt(a, "spaceId") {
        initial.push(json!({ "type": "m.space.parent", "state_key": sp, "content": { "via": [sp.split_once(':').map(|x| x.1).unwrap_or_default()], "canonical": true } }));
    }
    body["initial_state"] = initial.into();
    if space {
        body["creation_content"] = json!({ "type": "m.space" });
        body["power_level_content_override"] = json!({ "events_default": 100, "invite": 0 });
    }
    let v = c.api.post("/_matrix/client/v3/createRoom", &body).await?;
    let id = v["room_id"].as_str().ok_or_else(|| Error::invalid("No room came back"))?.to_owned();
    ensure_room(c, &id, Membership::Joined);
    if is_dm
        && let Some(user) = invite.first()
    {
        let mut direct = c.account_data("m.direct").unwrap_or(json!({}));
        let list = direct.as_object_mut().map(|o| o.entry(user.clone()).or_insert(json!([]))).expect("an object");
        if let Some(l) = list.as_array_mut() {
            l.push(id.clone().into());
        }
        c.put_account_data("m.direct", direct).await?;
    }
    if let Some(sp) = opt(a, "spaceId") {
        spaces::add(c, &id, sp, false).await.ok();
    }
    sync::wake();
    wait_for_room(c, &id, 10_000).await;
    Ok(id)
}

async fn mark_read(c: &Client, room: &str, thread: Option<&str>, fully: bool) -> Result<()> {
    let Some(newest) = timeline::newest_event(c, room, thread) else { return Ok(()) };
    let private = privacy(c)["readReceipts"] == false;
    let kind = if private { "m.read.private" } else { "m.read" };
    let mut body = json!({});
    if let Some(t) = thread {
        body["thread_id"] = t.into();
    }
    let already = thread.is_none() && c.with_room(room, |r| r.rec.receipts.get(&c.me).is_some_and(|x| x.event_id == newest)).unwrap_or(false);
    // Read here at once: a second mark meanwhile sends nothing.
    if thread.is_none() {
        c.with_room_mut(room, |r| {
            r.rec.receipts.insert(c.me.clone(), crate::model::Receipt { event_id: newest.clone(), ts: js::now_ms(), thread: None });
            r.rec.notification_count = 0;
            r.rec.highlight_count = 0;
            r.dirty = true;
        });
    }
    if !already {
        c.api.post(&format!("/_matrix/client/v3/rooms/{}/receipt/{kind}/{}", api::encode(room), api::encode(&newest)), &body).await?;
    }
    if thread.is_none() {
        if fully {
            c.api.post(&format!("/_matrix/client/v3/rooms/{}/read_markers", api::encode(room)), &json!({ "m.fully_read": newest })).await?;
            c.with_room_mut(room, |r| {
                r.rec.account_data.insert("m.fully_read".into(), json!({ "event_id": newest }));
            });
        }
        let marked = c.with_room(room, |r| ["m.marked_unread", "com.famedly.marked_unread"].iter().any(|k| r.rec.account_data.get(*k).and_then(|v| v["unread"].as_bool()).unwrap_or(false))).unwrap_or(false);
        if marked {
            set_marked_unread(c, room, false).await?;
        }
    }
    changed(c, room);
    Ok(())
}

async fn set_marked_unread(c: &Client, room: &str, unread: bool) -> Result<()> {
    let base = format!("/_matrix/client/v3/user/{}/rooms/{}/account_data", api::encode(&c.me), api::encode(room));
    c.api.put(&format!("{base}/m.marked_unread"), &json!({ "unread": unread })).await?;
    let _ = c.api.put(&format!("{base}/com.famedly.marked_unread"), &json!({ "unread": unread })).await;
    c.with_room_mut(room, |r| {
        r.rec.account_data.insert("m.marked_unread".into(), json!({ "unread": unread }));
        r.rec.account_data.insert("com.famedly.marked_unread".into(), json!({ "unread": unread }));
        r.dirty = true;
    });
    changed(c, room);
    Ok(())
}
