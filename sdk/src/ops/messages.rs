//! Sending, editing, reacting to, redacting and finding messages.

use serde_json::{Value, json};

use super::{changed, opt, privacy, s};
use crate::client::Client;
use crate::error::{Error, Result};
use std::rc::Rc;

use crate::timeline::{paginate, relations, send};
use crate::{api, markdown, media, search, timeline};


pub(super) async fn call(c: &Client, method: &str, a: &Value) -> Result<Option<Value>> {
    let me = c.me.clone();
    Ok(Some(match method {
        "paginate" => json!(paginate_view(c, s(a, "roomId")?, opt(a, "threadRoot"), a["count"].as_u64().unwrap_or(30) as u32).await?),
        // A timeline's whole list again, for a subscriber whose copy no longer matches.
        "timelineSnapshot" => {
            let topic = s(a, "topic")?;
            let key = topic.strip_prefix("timeline:").ok_or_else(|| crate::error::Error::invalid(format!("Not a timeline: {topic}")))?;
            timeline::snapshot(c, key);
            Value::Null
        }
        "paginateForward" => {
            let room = s(a, "roomId")?;
            let key = format!("{room}|{}", s(a, "threadRoot")?);
            json!(paginate::detached(c, room, &key, true, a["count"].as_u64().unwrap_or(30) as u32).await?)
        }
        "pin" => {
            pin(c, s(a, "roomId")?, s(a, "eventId")?, a["pinned"].as_bool().unwrap_or(true)).await?;
            Value::Null
        }
        "searchMessages" | "searchPage" => search::search_messages(c, serde_json::from_value(a.clone())?, method == "searchPage").await?,
        "send" => {
            let room = s(a, "roomId")?;
            let mut content = markdown::of_message(a);
            let reply = opt(a, "replyTo");
            if let Some(rel) = relation(c, room, opt(a, "threadRoot"), reply) {
                content["m.relates_to"] = rel;
            }
            mention_quoted(c, room, reply, &mut content);
            json!(send::enqueue_id(c, room, "m.room.message", content, opt(a, "threadRoot").map(str::to_owned), None, opt(a, "transactionId")).await?)
        }
        "edit" => {
            edit(c, a).await?;
            Value::Null
        }
        "sendSticker" => {
            let room = s(a, "roomId")?;
            let mut content = json!({ "body": s(a, "body")?, "url": s(a, "url")?, "info": a.get("info").cloned().unwrap_or(json!({})) });
            if let Some(rel) = relation(c, room, opt(a, "threadRoot"), None) {
                content["m.relates_to"] = rel;
            }
            json!(send::enqueue(c, room, "m.sticker", content, opt(a, "threadRoot").map(str::to_owned), None).await?)
        }
        "redact" => {
            let room = s(a, "roomId")?;
            let item = s(a, "itemId")?;
            if !send::cancel(c, room, item) {
                let id = event_id(c, room, item).await?;
                crate::optimistic::redact(c, room, &id, opt(a, "reason")).await?;
            }
            Value::Null
        }
        "react" => {
            react(c, s(a, "roomId")?, s(a, "itemId")?, s(a, "key")?).await?;
            Value::Null
        }
        "retrySend" => {
            send::retry(c, s(a, "roomId")?, s(a, "itemId")?)?;
            Value::Null
        }
        "typing" => {
            let room = s(a, "roomId")?;
            let typing = a["typing"].as_bool().unwrap_or(false);
            if typing && privacy(c)["typing"] == false {
                return Ok(Some(Value::Null));
            }
            let mut body = json!({ "typing": typing });
            if typing {
                body["timeout"] = 30_000.into();
            }
            c.api.put(&format!("/_matrix/client/v3/rooms/{}/typing/{}", api::encode(room), api::encode(&me)), &body).await?;
            Value::Null
        }
        "pollVote" => {
            let room = s(a, "roomId")?;
            let answers = a["answers"].clone();
            let content = json!({
                "m.relates_to": { "rel_type": "m.reference", "event_id": s(a, "pollId")? },
                "org.matrix.msc3381.poll.response": { "answers": answers },
                "m.selections": answers,
            });
            json!(send::enqueue(c, room, "org.matrix.msc3381.poll.response", content, None, None).await?)
        }
        "eventSource" => {
            let room = s(a, "roomId")?;
            let id = s(a, "eventId")?;
            let ev = relations::fetch_event(c, room, id).await?;
            let edit = c.with_room(room, |r| r.events().iter().rev().find(|e| e.relates_to() == Some(("m.replace", id)) && e.sender == ev.sender).map(source_of)).flatten();
            json!({ "original": source_of(&ev), "latest": edit })
        }
        "forward" => {
            let room = s(a, "roomId")?;
            let id = s(a, "eventId")?;
            let to = s(a, "to")?;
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
            if let Some(r) = opt(a, "reason") {
                body["reason"] = r.into();
            }
            c.api.post(&format!("/_matrix/client/v3/rooms/{}/report/{}", api::encode(s(a, "roomId")?), api::encode(s(a, "eventId")?)), &body).await?;
            Value::Null
        }
        _ => return Ok(None),
    }))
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

async fn pin(c: &Client, room: &str, event: &str, on: bool) -> Result<()> {
    // The pins as sync keeps them: shown changed at once.
    let current = c.with_room(room, |r| r.rec.state_content("m.room.pinned_events", "")).flatten();
    let mut pinned: Vec<Value> = current.and_then(|v| v["pinned"].as_array().cloned()).unwrap_or_default().into_iter().filter(|p| p != event).collect();
    if on {
        pinned.push(event.into());
    }
    crate::optimistic::state(c, room, "m.room.pinned_events", "", json!({ "pinned": pinned })).await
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
    // Still on its way: taken back where it is (not sent at all, if it can be).
    let pending = c.sends.borrow().pending_reaction(room, &target, key).map(|e| e.id.clone());
    if let Some(id) = pending {
        if !send::cancel(c, room, &id) {
            let sent = send::event_id_of(c, room, &id).await?;
            crate::optimistic::redact(c, room, &sent, None).await?;
        }
        changed(c, room);
        return Ok(());
    }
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
        c.runtime.clone().spawn(async move {
            let _ = c2.put_account_data("io.element.recent_emoji", recent).await;
        });
    } else {
        for id in mine {
            crate::optimistic::redact(c, room, &id, None).await?;
        }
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
        let mut nc = markdown::of_message(a);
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
        match markdown::html(body, false, a.get("emotes").and_then(Value::as_object)) {
            Some(h) => {
                o.insert("format".into(), "org.matrix.custom.html".into());
                o.insert("formatted_body".into(), h.into());
            }
            None => {
                o.remove("format");
                o.remove("formatted_body");
            }
        }
        if a.get("mentions").is_some_and(|m| !m.is_null()) {
            o.insert("m.mentions".into(), markdown::mentions(a.get("mentions")));
        }
        nc
    } else {
        markdown::of_message(a)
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
    let subscription = c.subscription(&key);
    timeline::set_pagination(c, &key, "loading");
    let out: Result<bool> = async {
        match thread {
            Some(t) if t.starts_with("at:") || t == "pinned" => paginate::detached(c, room, &key, false, count).await,
            Some(t) => paginate::thread_back(c, room, t, count).await,
            None => {
                // Show more of what's stored before asking the server.
                let Some(shown) = c.views.borrow_mut().get_mut(&key).map(|v| {
                    let shown = v.window;
                    v.window += count as usize;
                    shown
                }) else {
                    return Ok(true);
                };
                let more_loaded = c.with_room(room, |r| {
                    let from = timeline::chunks::shown_from(&r.rec);
                    r.events().iter().filter(|e| e.rec.seq >= from && timeline::shown(e) && e.thread_root().is_none()).nth(shown).is_some()
                }).unwrap_or(false);
                if more_loaded {
                    changed(c, room);
                } else {
                    paginate::back(c, room, count.max(20)).await?;
                }
                Ok(c.views.borrow().get(&key).is_none_or(|view| view.at_start()))
            }
        }
    }
    .await;
    let state = match &out {
        Ok(true) => "start",
        _ => "idle",
    };
    if c.subscription(&key) == subscription {
        timeline::set_pagination(c, &key, state);
    }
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
    // A GIF always moves; another format (a GIF picked as animated WebP) moves when the client says so.
    if mimetype == "image/gif" || a["animated"].as_bool() == Some(true) {
        info["is_animated"] = true.into();
    }
    let thumb = match (thumbnail, a.get("thumbnail")) {
        (Some(bytes), Some(t)) => {
            info["thumbnail_info"] = json!({ "mimetype": t["mimetype"], "size": bytes.len(), "w": t["width"], "h": t["height"] });
            Some((std::sync::Arc::new(bytes), t["mimetype"].as_str().unwrap_or("image/jpeg").to_owned()))
        }
        _ => None,
    };
    let mut content = json!({ "msgtype": msgtype, "body": filename, "filename": filename, "info": info });
    let caption = a["caption"].as_str().filter(|c| !c.is_empty()).map(|c| markdown::content(c, None, a.get("mentions"), false, a.get("emotes").and_then(Value::as_object)));
    if let Some(cap) = &caption {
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
    let data = std::sync::Arc::new(data);
    media::keep_local(&local, data.clone(), &mimetype);
    if let Some((b, m)) = &thumb {
        media::keep_local(&format!("{local}#thumb"), b.clone(), m);
    }
    let up = Rc::new(media::Upload {
        local_id: local.clone(),
        data,
        mimetype,
        filename,
        thumbnail: thumb,
        cancelled: std::cell::Cell::new(false),
    });
    send::enqueue(c, &room, "m.room.message", content, opt(&a, "threadRoot").map(str::to_owned), Some(up)).await?;
    Ok(())
}
