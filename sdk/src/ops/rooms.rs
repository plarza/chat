//! Joining, leaving, creating and tagging rooms; members, spaces and read state.

use serde_json::{Value, json};

use super::{changed, opt, privacy, s};
use super::notifications::set_room_mode;
use crate::client::Client;
use crate::error::{Error, Result};
use crate::model::Membership;
use crate::room::{members, spaces};
use crate::rows::{Cells, Shown};
use crate::{api, rt, room, timeline};


pub(super) async fn call(c: &Client, method: &str, a: &Value) -> Result<Option<Value>> {
    Ok(Some(match method {
        "joinRoom" => {
            let target = s(a, "idOrAlias")?;
            let via: Vec<String> = a["via"].as_array().map(|v| v.iter().filter_map(|x| x.as_str().map(str::to_owned)).collect()).unwrap_or_default();
            let mut path = format!("/_matrix/client/v3/join/{}", api::encode(target));
            for (k, v) in via.iter().enumerate() {
                path.push_str(if k == 0 { "?" } else { "&" });
                path.push_str(&format!("via={}", api::encode(v)));
            }
            let with = asked_to_talk(c, target);
            let v = c.api.post(&path, &json!({})).await?;
            let id = v["room_id"].as_str().ok_or_else(|| Error::invalid("No room came back"))?.to_owned();
            ensure_room(c, &id, Membership::Joined);
            if let Some(user) = with {
                add_direct(c, &user, &id).await.ok();
            }
            c.runtime.wake();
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
        "isBridged" => {
            let room = a.as_str().ok_or_else(|| Error::invalid("Missing room"))?;
            c.with_room(room, |r| {
                ["m.bridge", "uk.half-shot.bridge"].iter().any(|kind| r.rec.state.contains_key(*kind))
            }).unwrap_or(false).into()
        }
        "markRead" => {
            mark_read(c, s(a, "roomId")?, opt(a, "threadRoot"), a["fully"].as_bool().unwrap_or(false)).await?;
            Value::Null
        }
        "setFavourite" | "setLowPriority" => {
            let room = s(a, "roomId")?;
            let (tag, other, on) = if method == "setFavourite" { ("m.favourite", "m.lowpriority", a["favourite"].as_bool().unwrap_or(false)) } else { ("m.lowpriority", "m.favourite", a["lowPriority"].as_bool().unwrap_or(false)) };
            if on {
                crate::optimistic::tags(c, room, Some(tag), &[other]).await?;
            } else {
                crate::optimistic::tags(c, room, None, &[tag]).await?;
            }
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
            crate::optimistic::state(c, s(a, "roomId")?, "m.room.name", "", json!({ "name": s(a, "name")? })).await?;
            Value::Null
        }
        "setRoomTopic" => {
            crate::optimistic::state(c, s(a, "roomId")?, "m.room.topic", "", json!({ "topic": s(a, "topic")? })).await?;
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
        "profile" => {
            let user = a.as_str().unwrap_or_default();
            let v = c.api.get(&format!("/_matrix/client/v3/profile/{}", api::encode(user))).await?;
            json!({ "userId": user, "displayName": v["displayname"], "avatarUrl": v["avatar_url"] })
        }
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

/// Who asked for a chat of two, if that's what the invitation to `room` is: it says so in my own membership (`is_direct`).
fn asked_to_talk(c: &Client, room: &str) -> Option<String> {
    c.with_room(room, |r| {
        let mine = |e: &Value| e["type"] == "m.room.member" && e["state_key"] == c.me.as_str();
        let asked = r.rec.stripped.iter().filter_map(|s| serde_json::from_str::<Value>(s).ok()).find(mine).or_else(|| r.rec.state_event("m.room.member", &c.me))?;
        (asked["content"]["is_direct"] == true).then(|| asked["sender"].as_str().map(str::to_owned)).flatten()
    })
    .flatten()
}

/// `room` is a chat of two with `user`, for every app of mine (`m.direct`).
async fn add_direct(c: &Client, user: &str, room: &str) -> Result<()> {
    c.edit_account_data("m.direct", |current| {
        let mut direct = current.and_then(Value::as_object).cloned().unwrap_or_default();
        let mut rooms = direct.get(user).and_then(Value::as_array).cloned().unwrap_or_default();
        if !rooms.iter().any(|r| r == room) {
            rooms.push(room.into());
        }
        direct.insert(user.to_owned(), Value::Array(rooms));
        Value::Object(direct)
    }).await
}

async fn wait_for_room(c: &Client, room: &str, ms: u64) {
    c.runtime.until(room,ms,||c.with_room(room,|r|r.rec.membership==Membership::Joined && !r.rec.state.is_empty()).unwrap_or(false)).await;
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
        add_direct(c, user, &id).await?;
    }
    if let Some(sp) = opt(a, "spaceId") {
        spaces::add(c, &id, sp, false).await.ok();
    }
    c.runtime.wake();
    wait_for_room(c, &id, 10_000).await;
    Ok(id)
}

async fn mark_read(c:&Client,room:&str,thread:Option<&str>,fully:bool)->Result<()> {
    let lease=c.ensure_loaded(room).await?;
    let newest=timeline::newest_event(c,room,thread);
    drop(lease);
    let Some(newest)=newest else {return Ok(())};
    let base=format!("/_matrix/client/v3/rooms/{}",api::encode(room));
    let kind=if privacy(c)["readReceipts"]==false {"m.read.private"} else {"m.read"};
    let url=format!("{base}/receipt/{kind}/{}",api::encode(&newest));
    if let Some(root)=thread {
        c.api.post(&url,&json!({"thread_id":root})).await?;
        return Ok(())
    }

    // A receipt is visible immediately. Rejecting an older request must never
    // move the marker backwards over a later local or remote read.
    let mut current=crate::model::Receipt{event_id:newest.clone(),ts:rt::now_ms(),thread:None};
    let Some((old,counts,marker,marked))=c.with_room_mut(room,|r|{
        let record=&mut r.rec;
        let counts=(record.notification_count,record.highlight_count);
        if let Some(prev)=record.receipts.get(&c.me).filter(|prev|prev.event_id==newest) {current=prev.clone();}
        let old=record.receipts.insert(c.me.clone(),current.clone());
        let marker=record.account_data.get("m.fully_read").cloned();
        let marked=["m.marked_unread","com.famedly.marked_unread"].iter().any(|k|record.account_data.get(*k).is_some_and(|v|v["unread"]==true));
        record.notification_count=0;
        record.highlight_count=0;
        r.dirty=true;
        (old,counts,marker,marked)
    }) else {return Ok(())};
    changed(c,room);
    if old.as_ref().is_none_or(|r|r.event_id!=newest)
        && let Err(e)=c.api.post(&url,&json!({})).await {
        c.with_room_mut(room,|r|{
            if r.rec.receipts.get(&c.me)!=Some(&current) {return}
            if let Some(old)=old { r.rec.receipts.insert(c.me.clone(),old); }
            else { r.rec.receipts.remove(&c.me); }
            r.rec.notification_count=r.rec.notification_count.max(counts.0);
            r.rec.highlight_count=r.rec.highlight_count.max(counts.1);
            r.dirty=true;
        });
        changed(c,room);
        return Err(e)
    }
    if !c.with_room(room,|r|r.rec.receipts.get(&c.me)==Some(&current)).unwrap_or(false) {return Ok(())}
    if fully && !marker.is_some_and(|v|v["event_id"]==newest) {
        c.api.post(&format!("{base}/read_markers"),&json!({"m.fully_read":newest})).await?;
        c.with_room_mut(room,|r|{
            if r.rec.receipts.get(&c.me)==Some(&current) {
                r.rec.account_data.insert("m.fully_read".into(),json!({"event_id":newest}));
                r.dirty=true;
            }
        });
        changed(c,room);
    }
    if marked {set_marked_unread(c,room,false).await?;}
    Ok(())
}

async fn set_marked_unread(c: &Client, room: &str, unread: bool) -> Result<()> {
    crate::optimistic::room_data(c, room, &["m.marked_unread", "com.famedly.marked_unread"], json!({ "unread": unread })).await
}

/// Someone in the server's directory.
pub struct User(String, Option<String>, Option<String>);

impl Shown for User {
    const COLUMNS: usize = 3;
    fn put(&self, r: &mut Cells) {
        r.text(&self.0);
        r.some(self.1.as_deref());
        r.some(self.2.as_deref());
    }
}

pub async fn users(c: &Client, a: &Value) -> Result<Vec<User>> {
    let v = c.api.post("/_matrix/client/v3/user_directory/search", &json!({ "search_term": s(a, "term")?, "limit": a["limit"].as_u64().unwrap_or(20) })).await?;
    let text = |v: &Value| v.as_str().map(str::to_owned);
    Ok(v["results"].as_array().into_iter().flatten().filter_map(|u| Some(User(text(&u["user_id"])?, text(&u["display_name"]), text(&u["avatar_url"])))).collect())
}

/// A room you were in.
pub struct Past {
    id: String,
    name: String,
    avatar: Option<String>,
    is_space: bool,
    banned: bool,
}

impl Shown for Past {
    const COLUMNS: usize = 5;
    fn put(&self, r: &mut Cells) {
        r.text(&self.id);
        r.text(&self.name);
        r.some(self.avatar.as_deref());
        r.int(self.is_space.into());
        r.int(self.banned.into());
    }
}

pub fn left(c: &Client) -> Vec<Past> {
    let rooms = c.rooms.borrow();
    let gone = rooms.values().filter(|r| matches!(r.rec.membership, Membership::Left | Membership::Banned));
    let mut all: Vec<Past> = gone
        .map(|r| Past {
            id: r.rec.id.clone(),
            name: room::name(&r.rec, &c.me),
            avatar: r.rec.any_state("m.room.avatar", "").and_then(|x| x["url"].as_str().map(str::to_owned)),
            is_space: r.rec.is_space(),
            banned: r.rec.membership == Membership::Banned,
        })
        .collect();
    all.sort_unstable_by(|a, b| a.name.cmp(&b.name).then_with(|| a.id.cmp(&b.id)));
    all
}
