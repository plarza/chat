//! Every request of the UI (`Api` in protocol.ts), by name, and the topics it subscribes to.

use std::collections::BTreeSet;
use std::rc::Rc;

use serde_json::{Value, json};

use crate::client::{Client, View};
use crate::error::{Error, Result};
use crate::model::Membership;
use crate::{api, js, media, members, paginate, push, recovery, relations, room, search, send, spaces, sync, timeline, verify};

fn s<'a>(a: &'a Value, k: &str) -> Result<&'a str> {
    a.get(k).and_then(Value::as_str).ok_or_else(|| Error::invalid(format!("Missing {k}")))
}
fn opt<'a>(a: &'a Value, k: &str) -> Option<&'a str> {
    a.get(k).and_then(Value::as_str).filter(|s| !s.is_empty())
}
fn path_room(room: &str) -> String {
    api::encode(room)
}

fn changed(c: &Client, room: &str) {
    let mut set = BTreeSet::new();
    set.insert(room.to_owned());
    c.refresh(&set);
}

/// A timeline item's id (an event id, or `txn:<id>` for one sent here) as an event id, waiting
/// for a send still going out.
async fn event_id(c: &Client, room: &str, item: &str) -> Result<String> {
    if item.starts_with('$') {
        return Ok(item.to_owned());
    }
    if let Some(txn) = item.strip_prefix("txn:") {
        // Sent and arrived: the timeline holds it under its txn.
        if let Some(id) = c.with_room(room, |r| r.events().iter().rev().find(|e| e.txn_id() == Some(txn)).map(|e| e.event_id.clone())).flatten() {
            return Ok(id);
        }
        return send::event_id_of(c, room, item).await;
    }
    Ok(item.to_owned())
}

fn privacy(c: &Client) -> Value {
    c.account_data("network.aza.chat.privacy").unwrap_or(Value::Null)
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

fn relation(c: &Client, room: &str, thread: Option<&str>, reply: Option<&str>) -> Option<Value> {
    match (thread, reply) {
        (Some(root), Some(r)) => Some(json!({ "rel_type": "m.thread", "event_id": root, "is_falling_back": false, "m.in_reply_to": { "event_id": r } })),
        (Some(root), None) => {
            let latest = timeline::newest_event(c, room, Some(root)).unwrap_or_else(|| root.to_owned());
            Some(json!({ "rel_type": "m.thread", "event_id": root, "is_falling_back": true, "m.in_reply_to": { "event_id": latest } }))
        }
        (None, Some(r)) => Some(json!({ "m.in_reply_to": { "event_id": r } })),
        (None, None) => None,
    }
}

/// The sender of a quoted message goes in the reply's mentions.
fn mention_quoted(c: &Client, room: &str, reply: Option<&str>, content: &mut Value) {
    let Some(r) = reply else { return };
    let sender = c.with_room(room, |x| x.find(r).map(|e| e.sender.clone())).flatten().or_else(|| c.fetched.borrow().get(r).cloned().flatten().map(|e| e.sender.clone()));
    if let Some(s) = sender
        && s != c.me
    {
        let m = content.as_object_mut().map(|o| o.entry("m.mentions").or_insert(json!({}))).expect("content is an object");
        let ids = m.as_object_mut().map(|o| o.entry("user_ids").or_insert(json!([]))).expect("mentions is an object");
        if let Some(a) = ids.as_array_mut()
            && !a.iter().any(|x| x == &Value::String(s.clone()))
        {
            a.push(s.into());
        }
    }
}

pub async fn call(c: &Client, method: &str, a: Value) -> Result<Value> {
    let me = c.me.clone();
    Ok(match method {
        // ---- session -------------------------------------------------------------------------
        "accountUrl" => json!(c.api.session().oauth.and_then(|o| o.account_management_uri)),
        "setDisplayName" => {
            let name = a.as_str().unwrap_or_default();
            c.api.put(&format!("/_matrix/client/v3/profile/{}/displayname", api::encode(&me)), &json!({ "displayname": name })).await?;
            c.profile.borrow_mut().0 = Some(name.to_owned());
            c.emit_session();
            Value::Null
        }
        "setAvatarUrl" => {
            let url = s(&a, "url")?;
            c.api.put(&format!("/_matrix/client/v3/profile/{}/avatar_url", api::encode(&me)), &json!({ "avatar_url": url })).await?;
            c.profile.borrow_mut().1 = Some(url.to_owned());
            c.emit_session();
            Value::Null
        }
        "setPresence" => {
            let state = a.as_str().unwrap_or("online");
            c.api.put(&format!("/_matrix/client/v3/presence/{}/status", api::encode(&me)), &json!({ "presence": state })).await?;
            Value::Null
        }
        "getAccountData" => c.account_data(a.as_str().unwrap_or_default()).unwrap_or(Value::Null),
        "setAccountData" => {
            recovery::put_account_data(c, s(&a, "type")?, a["content"].clone()).await?;
            Value::Null
        }

        // ---- crypto --------------------------------------------------------------------------
        "recover" => {
            recovery::recover(c, a.as_str().unwrap_or_default()).await?;
            Value::Null
        }
        "enableRecovery" => json!(recovery::enable(c, a.as_str()).await?),
        "resetRecoveryKey" => json!(recovery::reset_key(c).await?),
        "resetIdentity" => recovery::reset_identity(c).await?,
        "confirmIdentityReset" => {
            recovery::confirm_reset(c, opt(&a, "password")).await?;
            Value::Null
        }
        "cancelIdentityReset" => {
            recovery::cancel_reset(c);
            Value::Null
        }
        "requestVerification" => {
            verify::request_verification(c, a.as_str().map(str::to_owned)).await?;
            Value::Null
        }
        "acceptVerification" => {
            verify::accept(c).await?;
            Value::Null
        }
        "startSas" => {
            verify::start_sas(c).await?;
            Value::Null
        }
        "scanQr" => {
            let bytes: Vec<u8> = match &a {
                Value::Array(x) => x.iter().filter_map(|n| n.as_u64().map(|n| n as u8)).collect(),
                Value::Object(o) => {
                    let mut v: Vec<(usize, u8)> = o.iter().filter_map(|(k, n)| Some((k.parse().ok()?, n.as_u64()? as u8))).collect();
                    v.sort();
                    v.into_iter().map(|x| x.1).collect()
                }
                _ => vec![],
            };
            verify::scan_qr(c, &bytes).await?;
            Value::Null
        }
        "confirmQr" => {
            verify::confirm_qr(c).await?;
            Value::Null
        }
        "confirmSas" => {
            verify::confirm_sas(c, a.as_bool().unwrap_or(false)).await?;
            Value::Null
        }
        "cancelVerification" => {
            verify::cancel(c).await?;
            Value::Null
        }
        "dismissVerification" => {
            verify::dismiss(c);
            Value::Null
        }

        // ---- rooms ---------------------------------------------------------------------------
        "joinRoom" => {
            let target = s(&a, "idOrAlias")?;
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
            c.api.post(&format!("/_matrix/client/v3/rooms/{}/leave", path_room(room)), &json!({})).await?;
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
            c.api.post(&format!("/_matrix/client/v3/rooms/{}/forget", path_room(&room)), &json!({})).await?;
            c.rooms.borrow_mut().remove(&room);
            let mut b = crate::store::Batch::default();
            b.del_room(&room);
            c.store.commit(b, false).await?;
            changed(c, &room);
            Value::Null
        }
        "enableEncryption" => {
            let room = a.as_str().unwrap_or_default();
            c.api.put(&format!("/_matrix/client/v3/rooms/{}/state/m.room.encryption/", path_room(room)), &json!({ "algorithm": "m.megolm.v1.aes-sha2" })).await?;
            Value::Null
        }
        "createRoom" => json!(create_room(c, &a).await?),
        "dmRoom" => {
            let user = a.as_str().unwrap_or_default();
            let direct = c.direct();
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
            mark_read(c, s(&a, "roomId")?, opt(&a, "threadRoot"), a["fully"].as_bool().unwrap_or(false)).await?;
            Value::Null
        }
        "setFavourite" | "setLowPriority" => {
            let room = s(&a, "roomId")?;
            let (tag, other, on) = if method == "setFavourite" { ("m.favourite", "m.lowpriority", a["favourite"].as_bool().unwrap_or(false)) } else { ("m.lowpriority", "m.favourite", a["lowPriority"].as_bool().unwrap_or(false)) };
            let base = format!("/_matrix/client/v3/user/{}/rooms/{}/tags", api::encode(&me), path_room(room));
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
            let room = s(&a, "roomId")?;
            let unread = a["unread"].as_bool().unwrap_or(false);
            set_marked_unread(c, room, unread).await?;
            Value::Null
        }
        "setNotificationMode" => {
            set_room_mode(c, s(&a, "roomId")?, s(&a, "mode")?).await?;
            Value::Null
        }
        "setRoomName" => {
            c.api.put(&format!("/_matrix/client/v3/rooms/{}/state/m.room.name/", path_room(s(&a, "roomId")?)), &json!({ "name": s(&a, "name")? })).await?;
            Value::Null
        }
        "setRoomTopic" => {
            c.api.put(&format!("/_matrix/client/v3/rooms/{}/state/m.room.topic/", path_room(s(&a, "roomId")?)), &json!({ "topic": s(&a, "topic")? })).await?;
            Value::Null
        }
        "invite" | "kick" | "ban" => {
            let mut body = json!({ "user_id": s(&a, "userId")? });
            if let Some(r) = opt(&a, "reason") {
                body["reason"] = r.into();
            }
            c.api.post(&format!("/_matrix/client/v3/rooms/{}/{method}", path_room(s(&a, "roomId")?)), &body).await?;
            Value::Null
        }
        "permissions" => members::permissions(c, a.as_str().unwrap_or_default()),
        "members" => members::members(c, a.as_str().unwrap_or_default()).await?,
        "searchUsers" => {
            let v = c.api.post("/_matrix/client/v3/user_directory/search", &json!({ "search_term": s(&a, "term")?, "limit": a["limit"].as_u64().unwrap_or(20) })).await?;
            Value::Array(v["results"].as_array().into_iter().flatten().map(|u| json!({ "userId": u["user_id"], "displayName": u["display_name"], "avatarUrl": u["avatar_url"] })).collect())
        }
        "profile" => {
            let user = a.as_str().unwrap_or_default();
            let v = c.api.get(&format!("/_matrix/client/v3/profile/{}", api::encode(user))).await?;
            json!({ "userId": user, "displayName": v["displayname"], "avatarUrl": v["avatar_url"] })
        }
        "spaceChildren" => spaces::hierarchy(c, a.as_str().unwrap_or_default()).await?,
        "addToSpace" => {
            spaces::add(c, s(&a, "roomId")?, s(&a, "spaceId")?, a["move"].as_bool().unwrap_or(false)).await?;
            Value::Null
        }
        "removeFromSpace" => {
            spaces::remove(c, s(&a, "roomId")?, s(&a, "spaceId")?).await?;
            Value::Null
        }
        "editableSpaces" => json!(spaces::editable(c)),
        "permalink" => {
            let room = s(&a, "roomId")?;
            let alias = c.with_room(room, |r| r.rec.state_str("m.room.canonical_alias", "", "alias")).flatten();
            let server = room.split_once(':').map(|x| x.1).unwrap_or_default();
            let base = format!("https://matrix.to/#/{}", api::encode(alias.as_deref().unwrap_or(room)));
            json!(match opt(&a, "eventId") {
                Some(e) => format!("{}/{}?via={}", format!("https://matrix.to/#/{}", api::encode(room)), api::encode(e), api::encode(server)),
                None if alias.is_some() => base,
                None => format!("{base}?via={}", api::encode(server)),
            })
        }
        "recentEmojis" => {
            let v = c.account_data("io.element.recent_emoji").unwrap_or(Value::Null);
            Value::Array(v["recent_emoji"].as_array().into_iter().flatten().filter_map(|e| e.get(0).cloned()).collect())
        }

        // ---- timeline ------------------------------------------------------------------------
        "paginate" => json!(paginate_view(c, s(&a, "roomId")?, opt(&a, "threadRoot"), a["count"].as_u64().unwrap_or(30) as u32).await?),
        "paginateForward" => {
            let room = s(&a, "roomId")?;
            let key = format!("{room}|{}", s(&a, "threadRoot")?);
            json!(paginate::detached(c, room, &key, true, a["count"].as_u64().unwrap_or(30) as u32).await?)
        }
        "pin" => {
            pin(c, s(&a, "roomId")?, s(&a, "eventId")?, a["pinned"].as_bool().unwrap_or(true)).await?;
            Value::Null
        }
        "searchMessages" => search::search_messages(c, s(&a, "term")?, opt(&a, "roomId"), a["limit"].as_u64().unwrap_or(100) as usize).await?,
        "searchRoom" => {
            search::search_room(c, s(&a, "id")?, s(&a, "roomId")?, s(&a, "term")?, a["maxEvents"].as_u64().unwrap_or(5000) as usize).await?;
            Value::Null
        }
        "cancelSearch" => {
            c.searches.borrow_mut().remove(a.as_str().unwrap_or_default());
            Value::Null
        }
        "send" => {
            let room = s(&a, "roomId")?;
            let mut content = a["content"].clone();
            let reply = opt(&a, "replyTo");
            if let Some(rel) = relation(c, room, opt(&a, "threadRoot"), reply) {
                content["m.relates_to"] = rel;
            }
            mention_quoted(c, room, reply, &mut content);
            let kind = opt(&a, "eventType").unwrap_or("m.room.message");
            json!(send::enqueue(c, room, kind, content, opt(&a, "threadRoot").map(str::to_owned), None).await?)
        }
        "cancelAttachment" => {
            let local = a.as_str().unwrap_or_default();
            let found = c.sends.borrow().echoes.iter().find(|e| e.upload.as_ref().is_some_and(|u| u.local_id == local)).map(|e| (e.room.clone(), e.id.clone()));
            if let Some((room, id)) = found {
                send::cancel(c, &room, &id);
            }
            Value::Null
        }
        "edit" => {
            edit(c, &a).await?;
            Value::Null
        }
        "sendSticker" => {
            let room = s(&a, "roomId")?;
            let mut content = json!({ "body": s(&a, "body")?, "url": s(&a, "url")?, "info": a.get("info").cloned().unwrap_or(json!({})) });
            if let Some(rel) = relation(c, room, opt(&a, "threadRoot"), None) {
                content["m.relates_to"] = rel;
            }
            json!(send::enqueue(c, room, "m.sticker", content, opt(&a, "threadRoot").map(str::to_owned), None).await?)
        }
        "redact" => {
            let room = s(&a, "roomId")?;
            let item = s(&a, "itemId")?;
            if !send::cancel(c, room, item) {
                let id = event_id(c, room, item).await?;
                let mut body = json!({});
                if let Some(r) = opt(&a, "reason") {
                    body["reason"] = r.into();
                }
                c.api.put(&format!("/_matrix/client/v3/rooms/{}/redact/{}/{}", path_room(room), api::encode(&id), send::new_txn()), &body).await?;
                sync::apply_redaction(c, room, &id, "local");
                changed(c, room);
            }
            Value::Null
        }
        "react" => {
            react(c, s(&a, "roomId")?, s(&a, "itemId")?, s(&a, "key")?).await?;
            Value::Null
        }
        "retrySend" => {
            send::retry(c, s(&a, "roomId")?, s(&a, "itemId")?)?;
            Value::Null
        }
        "typing" => {
            let room = s(&a, "roomId")?;
            let typing = a["typing"].as_bool().unwrap_or(false);
            if typing && privacy(c)["typing"] == false {
                return Ok(Value::Null);
            }
            let mut body = json!({ "typing": typing });
            if typing {
                body["timeout"] = 30_000.into();
            }
            c.api.put(&format!("/_matrix/client/v3/rooms/{}/typing/{}", path_room(room), api::encode(&me)), &body).await?;
            Value::Null
        }
        "pollVote" => {
            let room = s(&a, "roomId")?;
            let answers = a["answers"].clone();
            let content = json!({
                "m.relates_to": { "rel_type": "m.reference", "event_id": s(&a, "pollId")? },
                "org.matrix.msc3381.poll.response": { "answers": answers },
                "m.selections": answers,
            });
            json!(send::enqueue(c, room, "org.matrix.msc3381.poll.response", content, None, None).await?)
        }
        "focusEvent" => Value::Null,
        "eventSource" => {
            let room = s(&a, "roomId")?;
            let id = s(&a, "eventId")?;
            let ev = relations::fetch_event(c, room, id).await?;
            let edit = c.with_room(room, |r| r.events().iter().rev().find(|e| e.relates_to() == Some(("m.replace", id)) && e.sender == ev.sender).map(|e| source_of(e))).flatten();
            json!({ "original": source_of(&ev), "latest": edit })
        }
        "forward" => {
            let room = s(&a, "roomId")?;
            let id = s(&a, "eventId")?;
            let to = s(&a, "to")?;
            let ev = relations::fetch_event(c, room, id).await?;
            let edit = c.with_room(room, |r| r.events().iter().rev().find(|e| e.relates_to() == Some(("m.replace", id)) && e.sender == ev.sender).map(|e| e.content["m.new_content"].clone())).flatten();
            let mut content = edit.unwrap_or_else(|| ev.content.clone());
            if let Some(o) = content.as_object_mut() {
                o.remove("m.relates_to");
                o.remove("m.new_content");
                o.remove("m.mentions");
            }
            if ev.encrypted && ev.rec.clear.is_none() {
                return Err(Error::invalid("That message can't be read, so it can't be forwarded"));
            }
            json!(send::enqueue(c, to, &ev.kind, content, None, None).await?)
        }
        "report" => {
            let mut body = json!({});
            if let Some(r) = opt(&a, "reason") {
                body["reason"] = r.into();
            }
            c.api.post(&format!("/_matrix/client/v3/rooms/{}/report/{}", path_room(s(&a, "roomId")?), api::encode(s(&a, "eventId")?)), &body).await?;
            Value::Null
        }
        "ignoreUser" | "unignoreUser" => {
            let user = a.as_str().unwrap_or_default();
            let mut list = c.account_data("m.ignored_user_list").unwrap_or(json!({ "ignored_users": {} }));
            if !list["ignored_users"].is_object() {
                list["ignored_users"] = json!({});
            }
            let o = list["ignored_users"].as_object_mut().expect("an object");
            if method == "ignoreUser" {
                o.insert(user.to_owned(), json!({}));
            } else {
                o.remove(user);
            }
            recovery::put_account_data(c, "m.ignored_user_list", list).await?;
            let all: BTreeSet<String> = c.rooms.borrow().keys().cloned().collect();
            c.refresh(&all);
            Value::Null
        }
        "ignoredUsers" => json!(c.ignored().into_iter().collect::<Vec<_>>()),
        "api" => {
            let m = s(&a, "method")?;
            let p = s(&a, "path")?;
            if !p.starts_with("/_matrix/") {
                return Err(Error::invalid("Only Matrix API paths"));
            }
            let body = a.get("body").filter(|b| !b.is_null());
            c.api.json(m, p, body).await?
        }
        "notificationSettings" => notification_settings(c).await?,
        "setNotificationSetting" => {
            set_notification_setting(c, s(&a, "key")?, &a["value"]).await?;
            Value::Null
        }
        "setKeyword" => {
            let kw = s(&a, "keyword")?;
            let path = format!("/_matrix/client/v3/pushrules/global/content/{}", api::encode(kw));
            if a["on"].as_bool().unwrap_or(false) {
                c.api.put(&path, &json!({ "pattern": kw, "actions": ["notify", { "set_tweak": "sound", "value": "default" }, { "set_tweak": "highlight" }] })).await?;
            } else {
                c.api.delete(&path).await?;
            }
            refresh_push_rules(c).await;
            Value::Null
        }
        // ---- what a call widget needs ------------------------------------------------------
        "watchRoom" => {
            c.watched.borrow_mut().insert(a.as_str().unwrap_or_default().to_owned());
            Value::Null
        }
        "unwatchRoom" => {
            c.watched.borrow_mut().remove(a.as_str().unwrap_or_default());
            Value::Null
        }
        "roomState" => {
            let room = s(&a, "roomId")?;
            let kind = s(&a, "type")?;
            let key = opt(&a, "stateKey");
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
            let room = s(&a, "roomId")?;
            let kind = s(&a, "type")?;
            let limit = a["limit"].as_u64().unwrap_or(50) as usize;
            c.ensure_loaded(room).await?;
            Value::Array(c.with_room(room, |r| r.events().iter().rev().filter(|e| e.kind == kind && !e.is_state()).take(limit).map(|e| widget_json(room, e)).collect()).unwrap_or_default())
        }
        "sendRaw" => send_raw(c, &a).await?,
        "sendToDevice" => {
            send_to_device(c, &a).await?;
            Value::Null
        }
        "mxcThumbnail" => {
            return Err(Error::invalid("Use media()"));
        }
        _ => return Err(Error::invalid(format!("Unknown method {method}"))),
    })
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
        Some(key) => format!("/_matrix/client/v3/rooms/{}/state/{}/{}{q}", path_room(room), api::encode(kind), api::encode(key)),
        None => {
            let encrypted = c.with_room(room, |r| r.rec.is_encrypted()).unwrap_or(false);
            let (kind, content) = if encrypted { ("m.room.encrypted".to_owned(), crate::crypto::encrypt(c, room, kind, &content).await?) } else { (kind.to_owned(), content) };
            let path = format!("/_matrix/client/v3/rooms/{}/send/{}/{}{q}", path_room(room), api::encode(&kind), send::new_txn());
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

fn source_of(e: &crate::model::Ev) -> String {
    match &e.rec.clear {
        Some(clear) => {
            let mut raw: Value = serde_json::from_str(&e.rec.raw).unwrap_or(Value::Null);
            let clear: Value = serde_json::from_str(clear).unwrap_or(Value::Null);
            raw["type"] = clear["type"].clone();
            raw["content"] = clear["content"].clone();
            serde_json::to_string_pretty(&raw).unwrap_or_default()
        }
        None => serde_json::from_str::<Value>(&e.rec.raw).ok().and_then(|v| serde_json::to_string_pretty(&v).ok()).unwrap_or_else(|| e.rec.raw.clone()),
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
        recovery::put_account_data(c, "m.direct", direct).await?;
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
        c.api.post(&format!("/_matrix/client/v3/rooms/{}/receipt/{kind}/{}", path_room(room), api::encode(&newest)), &body).await?;
    }
    if thread.is_none() {
        if fully {
            c.api.post(&format!("/_matrix/client/v3/rooms/{}/read_markers", path_room(room)), &json!({ "m.fully_read": newest })).await?;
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
    let base = format!("/_matrix/client/v3/user/{}/rooms/{}/account_data", api::encode(&c.me), path_room(room));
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

async fn refresh_push_rules(c: &Client) {
    if let Ok(v) = c.api.get("/_matrix/client/v3/pushrules/").await {
        c.account.borrow_mut().insert("m.push_rules".into(), v);
        let all: BTreeSet<String> = c.rooms.borrow().keys().cloned().collect();
        c.refresh(&all);
    }
}

async fn set_room_mode(c: &Client, room: &str, mode: &str) -> Result<()> {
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
    refresh_push_rules(c).await;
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
            c.account.borrow_mut().insert("m.push_rules".into(), r.clone());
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

async fn pin(c: &Client, room: &str, event: &str, on: bool) -> Result<()> {
    let path = format!("/_matrix/client/v3/rooms/{}/state/m.room.pinned_events/", path_room(room));
    let current = match c.api.get(&path).await {
        Ok(v) => v["pinned"].as_array().cloned().unwrap_or_default(),
        Err(e) if e.status() == Some(404) => vec![],
        Err(e) => return Err(e),
    };
    let mut pinned: Vec<Value> = current.into_iter().filter(|p| p != event).collect();
    if on {
        pinned.push(event.into());
    }
    c.api.put(&path, &json!({ "pinned": pinned })).await?;
    Ok(())
}

async fn react(c: &Client, room: &str, item: &str, key: &str) -> Result<()> {
    let target = event_id(c, room, item).await?;
    let mine: Vec<String> = c
        .with_room(room, |r| {
            r.events()
                .iter()
                .filter(|e| e.kind == "m.reaction" && e.sender == c.me && !e.redacted && e.relates_to() == Some(("m.annotation", target.as_str())) && e.content["m.relates_to"]["key"] == key)
                .map(|e| e.event_id.clone())
                .collect()
        })
        .unwrap_or_default();
    if mine.is_empty() {
        let content = json!({ "m.relates_to": { "rel_type": "m.annotation", "event_id": target, "key": key } });
        send::enqueue(c, room, "m.reaction", content, None, None).await?;
        // Recently used, for the picker (every device's).
        let mut recent = c.account_data("io.element.recent_emoji").unwrap_or(json!({ "recent_emoji": [] }));
        let mut list: Vec<Value> = recent["recent_emoji"].as_array().cloned().unwrap_or_default();
        let count = list.iter().find(|e| e[0] == key).and_then(|e| e[1].as_u64()).unwrap_or(0);
        list.retain(|e| e[0] != key);
        list.insert(0, json!([key, count + 1]));
        list.truncate(100);
        recent["recent_emoji"] = list.into();
        let c2 = c.clone();
        js::spawn(async move {
            let _ = recovery::put_account_data(&c2, "io.element.recent_emoji", recent).await;
        });
    } else {
        for id in mine {
            c.api.put(&format!("/_matrix/client/v3/rooms/{}/redact/{}/{}", path_room(room), api::encode(&id), send::new_txn()), &json!({})).await?;
            sync::apply_redaction(c, room, &id, "local");
        }
        changed(c, room);
    }
    Ok(())
}

async fn edit(c: &Client, a: &Value) -> Result<()> {
    let room = s(a, "roomId")?;
    let item = s(a, "itemId")?;
    // Still going out: change what goes.
    let pending = c.sends.borrow().find(item).filter(|e| e.room == room && e.state == send::State::Sending).map(|e| e.txn.clone());
    if let Some(txn) = pending
        && !a["caption"].as_bool().unwrap_or(false)
    {
        let mut nc = a["content"].clone();
        if let Some(o) = nc.as_object_mut() {
            let rel = c.sends.borrow().find(&txn).map(|e| e.content["m.relates_to"].clone());
            if let Some(r) = rel.filter(|r| !r.is_null()) {
                o.insert("m.relates_to".into(), r);
            }
        }
        if let Some(e) = c.sends.borrow_mut().echoes.iter_mut().find(|e| e.txn == txn) {
            e.content = nc;
        }
        changed(c, room);
        return Ok(());
    }
    let target = event_id(c, room, item).await?;
    let original = relations::fetch_event(c, room, &target).await?;
    let new_content = if a["caption"].as_bool().unwrap_or(false) {
        let mut nc = original.content.clone();
        let latest = c.with_room(room, |r| r.events().iter().rev().find(|e| e.relates_to() == Some(("m.replace", target.as_str()))).map(|e| e.content["m.new_content"].clone())).flatten();
        if let Some(l) = latest.filter(|l| l.is_object()) {
            nc = l;
        }
        let o = nc.as_object_mut().ok_or_else(|| Error::invalid("Not a message"))?;
        o.remove("m.relates_to");
        let filename = o.get("filename").and_then(Value::as_str).map(str::to_owned).or_else(|| o.get("body").and_then(Value::as_str).map(str::to_owned));
        let body = s(a, "body")?;
        o.insert("body".into(), body.into());
        if let Some(f) = filename {
            o.insert("filename".into(), f.into());
        }
        match opt(a, "html") {
            Some(h) => {
                o.insert("format".into(), "org.matrix.custom.html".into());
                o.insert("formatted_body".into(), h.into());
            }
            None => {
                o.remove("format");
                o.remove("formatted_body");
            }
        }
        if let Some(m) = a.get("mentions").filter(|m| !m.is_null()) {
            o.insert("m.mentions".into(), m.clone());
        }
        nc
    } else {
        a["content"].clone()
    };
    let mut fallback = new_content.clone();
    if let Some(o) = fallback.as_object_mut() {
        let b = o.get("body").and_then(Value::as_str).unwrap_or_default().to_owned();
        o.insert("body".into(), format!("* {b}").into());
        if let Some(h) = o.get("formatted_body").and_then(Value::as_str).map(str::to_owned) {
            o.insert("formatted_body".into(), format!("* {h}").into());
        }
        o.insert("m.new_content".into(), new_content);
        o.insert("m.relates_to".into(), json!({ "rel_type": "m.replace", "event_id": target }));
        o.insert("m.mentions".into(), json!({}));
    }
    send::enqueue(c, room, &original.kind, fallback, None, None).await?;
    Ok(())
}

/// A page back in a view (room, thread, or window around an event).
async fn paginate_view(c: &Client, room: &str, thread: Option<&str>, count: u32) -> Result<bool> {
    let key = match thread {
        Some(t) => format!("{room}|{t}"),
        None => room.to_owned(),
    };
    timeline::set_pagination(c, &key, "loading");
    let out: Result<bool> = async {
        match thread {
            Some(t) if t.starts_with("at:") || t == "pinned" => paginate::detached(c, room, &key, false, count).await,
            Some(t) => paginate::thread_back(c, room, t, count).await,
            None => {
                // Show more of what's stored before asking the server.
                let (shown, stored) = {
                    let views = c.views.borrow();
                    let w = views.get(&key).map(|v| v.window).unwrap_or(0);
                    let stored = c.with_room(room, |r| {
                        let from = r.rec.gaps.iter().map(|g| g.before_seq).max().unwrap_or(i64::MIN);
                        r.events().iter().filter(|e| e.rec.seq >= from && timeline::shown(e) && e.thread_root().is_none()).count()
                    }).unwrap_or(0);
                    (w, stored)
                };
                if let Some(v) = c.views.borrow_mut().get_mut(&key) {
                    v.window += count as usize;
                }
                if stored > shown {
                    changed(c, room);
                    // Load older from the store if the loaded tail is all shown.
                    return Ok(false);
                }
                paginate::back(c, room, count.max(20)).await
            }
        }
    }
    .await;
    let state = match &out {
        Ok(true) => "start",
        _ => "idle",
    };
    timeline::set_pagination(c, &key, state);
    out
}

pub async fn send_attachment(c: &Client, a: Value, data: Vec<u8>, thumbnail: Option<Vec<u8>>) -> Result<()> {
    let room = s(&a, "roomId")?.to_owned();
    let kind = s(&a, "kind")?;
    let mimetype = s(&a, "mimetype")?.to_owned();
    let filename = s(&a, "filename")?.to_owned();
    let local = s(&a, "localId")?.to_owned();
    let msgtype = match kind {
        "image" => "m.image",
        "video" => "m.video",
        "audio" => "m.audio",
        _ => "m.file",
    };
    let mut info = json!({ "mimetype": mimetype, "size": data.len() });
    if let Some(w) = a["width"].as_u64() {
        info["w"] = w.into();
    }
    if let Some(h) = a["height"].as_u64() {
        info["h"] = h.into();
    }
    if let Some(d) = a["durationMs"].as_u64() {
        info["duration"] = d.into();
    }
    if let Some(b) = opt(&a, "blurhash") {
        info["xyz.amorgan.blurhash"] = b.into();
    }
    if mimetype == "image/gif" {
        info["is_animated"] = true.into();
    }
    let thumb = match (&thumbnail, a.get("thumbnail")) {
        (Some(bytes), Some(t)) => {
            info["thumbnail_info"] = json!({ "mimetype": t["mimetype"], "size": bytes.len(), "w": t["width"], "h": t["height"] });
            Some((bytes.clone(), t["mimetype"].as_str().unwrap_or("image/jpeg").to_owned()))
        }
        _ => None,
    };
    let mut content = json!({ "msgtype": msgtype, "body": filename, "filename": filename, "info": info });
    if let Some(cap) = a.get("captionContent").filter(|v| v.is_object()) {
        // The caption's text: the body; the file's name stays its own.
        for k in ["body", "format", "formatted_body", "m.mentions"] {
            if let Some(v) = cap.get(k) {
                content[k] = v.clone();
            }
        }
    }
    let reply = opt(&a, "replyTo");
    if let Some(rel) = relation(c, &room, opt(&a, "threadRoot"), reply) {
        content["m.relates_to"] = rel;
    }
    mention_quoted(c, &room, reply, &mut content);
    let data = Rc::new(data);
    media::keep_local(&local, data.clone(), &mimetype);
    if let Some((b, m)) = &thumb {
        media::keep_local(&format!("{local}#thumb"), Rc::new(b.clone()), m);
    }
    let up = Rc::new(media::Upload {
        local_id: local.clone(),
        data: Rc::try_unwrap(data.clone()).unwrap_or_else(|d| (*d).clone()),
        mimetype,
        filename,
        thumbnail: thumb,
        cancelled: std::cell::Cell::new(false),
        progress: std::cell::RefCell::new(None),
    });
    send::enqueue(c, &room, "m.room.message", content, opt(&a, "threadRoot").map(str::to_owned), Some(up)).await?;
    Ok(())
}

/// Starts a topic: `timeline:<room>[|<thread>|pinned|at:<event>]` or `typing:<room>`.
pub async fn subscribe(c: &Client, topic: &str) -> Result<()> {
    let Some(key) = topic.strip_prefix("timeline:") else {
        if let Some(room) = topic.strip_prefix("typing:") {
            let users = c.with_room(room, |r| r.typing.clone()).unwrap_or_default();
            c.emit(topic, "snapshot", &serde_json::to_string(&users)?);
        }
        if topic == "rooms" {
            c.emit("rooms", "snapshot", &room::snapshot(c));
        }
        return Ok(());
    };
    let (room, rest) = match key.split_once('|') {
        Some((r, t)) => (r.to_owned(), Some(t.to_owned())),
        None => (key.to_owned(), None),
    };
    if !c.room_exists(&room) {
        return Err(Error::invalid(format!("Unknown room {room}")));
    }
    let (thread, special) = match rest.as_deref() {
        Some("pinned") => (None, Some("pinned".to_owned())),
        Some(at) if at.starts_with("at:") => (None, Some(at.to_owned())),
        Some(t) => (Some(t.to_owned()), None),
        None => (None, None),
    };
    // The view first, so what arrives meanwhile is shown in it.
    c.views.borrow_mut().insert(key.to_owned(), View { room: room.clone(), thread: thread.clone(), special: special.clone(), items: vec![], pagination: "idle", window: 40 });
    c.ensure_loaded(&room).await?;
    match special.as_deref() {
        Some("pinned") => {
            let pinned: Vec<String> = c.with_room(&room, |r| r.rec.state_content("m.room.pinned_events", "").and_then(|p| p["pinned"].as_array().map(|a| a.iter().filter_map(|x| x.as_str().map(str::to_owned)).collect()))).flatten().unwrap_or_default();
            // All at once: each one not stored is a request.
            let fetches = pinned.iter().take(100).map(|id| relations::fetch_event(c, &room, id));
            let events: Vec<_> = futures_util::future::join_all(fetches).await.into_iter().filter_map(|r| r.ok()).collect();
            c.detached.borrow_mut().insert(key.to_owned(), paginate::Detached { events, reached_start: false, reached_end: true, ..Default::default() });
        }
        Some(at) => {
            let d = paginate::context(c, &room, &at[3..]).await?;
            c.detached.borrow_mut().insert(key.to_owned(), d);
        }
        None => {
            if let Some(t) = &thread {
                let _ = relations::fetch_event(c, &room, t).await;
                let c2 = c.clone();
                let (r2, t2) = (room.clone(), t.clone());
                js::spawn(async move {
                    let _ = paginate::thread_back(&c2, &r2, &t2, 50).await;
                });
            } else {
                c.subscribed.borrow_mut().insert(room.clone());
                sync::wake();
                // Nothing stored at all: a page now, rather than wait for sync.
                let empty = c.with_room(&room, |r| !r.rec.reached_start && r.events().is_empty()).unwrap_or(false);
                if empty {
                    let c2 = c.clone();
                    let r2 = room.clone();
                    let k2 = key.to_owned();
                    js::spawn(async move {
                        timeline::set_pagination(&c2, &k2, "loading");
                        let done = paginate::back(&c2, &r2, 30).await.unwrap_or(false);
                        timeline::set_pagination(&c2, &k2, if done { "start" } else { "idle" });
                    });
                }
            }
        }
    }
    let items = timeline::items(c, c.views.borrow().get(key).expect("inserted above"));
    if let Some(v) = c.views.borrow_mut().get_mut(key) {
        v.items = items;
    }
    timeline::snapshot(c, key);
    recovery::fetch_missing(c);
    Ok(())
}

pub fn unsubscribe(c: &Client, topic: &str) {
    let Some(key) = topic.strip_prefix("timeline:") else { return };
    let removed = c.views.borrow_mut().remove(key);
    c.detached.borrow_mut().remove(key);
    if let Some(v) = removed
        && v.thread.is_none()
        && v.special.is_none()
        && !c.views.borrow().values().any(|o| o.room == v.room && o.thread.is_none() && o.special.is_none())
    {
        c.subscribed.borrow_mut().remove(&v.room);
    }
}

pub fn _p(_: &push::Unread) {}
