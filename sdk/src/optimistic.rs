//! Every change you make shows at once: made here first, as if the server had already taken it,
//! then sent; put back as it was, and the error answered, only if the server refuses. Sync later
//! brings the server's own copy, which replaces the local one with the same thing.

use std::collections::BTreeSet;

use serde_json::{Value, json};

use crate::api;
use crate::client::Client;
use crate::error::Result;

/// Shows what changed in a room: its timeline, the room list and the spaces.
fn shown(c: &Client, room: &str) {
    c.refresh(&BTreeSet::from([room.to_owned()]));
}

/// A state event (a name, a topic, pins, a space's child): set here, then sent.
pub async fn state(c: &Client, room: &str, kind: &str, key: &str, content: Value) -> Result<()> {
    let local = json!({ "type": kind, "state_key": key, "content": content, "sender": c.me, "event_id": format!("$local-{}", crate::timeline::send::new_txn()), "origin_server_ts": c.now() });
    let before = c.with_room_mut(room, |r| {
        let old = r.rec.state.get(kind).and_then(|m| m.get(key)).cloned();
        r.rec.set_state(kind, key, local.to_string());
        r.dirty = true;
        old
    });
    shown(c, room);
    let path = format!("/_matrix/client/v3/rooms/{}/state/{}/{}", api::encode(room), api::encode(kind), api::encode(key));
    if let Err(e) = c.api.put(&path, &content).await {
        c.with_room_mut(room, |r| {
            if r.rec.state.get(kind).and_then(|m|m.get(key))!=Some(&local.to_string()) {return}
            match before.flatten() {
                Some(old) => r.rec.set_state(kind, key, old),
                None => {
                    if let Some(m) = r.rec.state.get_mut(kind) {
                        m.remove(key);
                    }
                    r.rec.state_ver += 1;
                    if kind == "m.room.member" {
                        r.rec.state_gen += 1;
                    }
                }
            }
            r.dirty = true;
        });
        shown(c, room);
        return Err(e);
    }
    Ok(())
}

/// A room's account data of yours (marked unread, the read marker): set here, then sent.
pub async fn room_data(c: &Client, room: &str, kinds: &[&str], content: Value) -> Result<()> {
    let before: Vec<Option<Value>> = c
        .with_room_mut(room, |r| {
            r.dirty = true;
            kinds.iter().map(|k| r.rec.account_data.insert((*k).to_owned(), content.clone())).collect()
        })
        .unwrap_or_default();
    shown(c, room);
    let base = format!("/_matrix/client/v3/user/{}/rooms/{}/account_data", api::encode(&c.me), api::encode(room));
    // The first is the one that counts; the rest are other clients' names for it.
    let first = c.api.put(&format!("{base}/{}", kinds[0]), &content).await;
    for k in &kinds[1..] {
        let _ = c.api.put(&format!("{base}/{k}"), &content).await;
    }
    if let Err(e) = first {
        c.with_room_mut(room, |r| {
            for (k, old) in kinds.iter().zip(before) {
                if r.rec.account_data.get(*k)!=Some(&content) {continue}
                match old {
                    Some(v) => r.rec.account_data.insert((*k).to_owned(), v),
                    None => r.rec.account_data.remove(*k),
                };
            }
            r.dirty = true;
        });
        shown(c, room);
        return Err(e);
    }
    Ok(())
}

/// A room's tags (favourite, low priority): `set` here, then each change sent.
pub async fn tags(c: &Client, room: &str, add: Option<&str>, remove: &[&str]) -> Result<()> {
    let before = c.with_room_mut(room, |r| {
        let old = r.rec.account_data.get("m.tag").cloned();
        let tags = r.rec.account_data.entry("m.tag".into()).or_insert(json!({ "tags": {} }));
        if !tags["tags"].is_object() {
            tags["tags"] = json!({});
        }
        let t = tags["tags"].as_object_mut().expect("an object");
        if let Some(a) = add {
            t.insert(a.into(), json!({ "order": 0.5 }));
        }
        for x in remove {
            t.remove(*x);
        }
        r.dirty = true;
        (old,tags.clone())
    });
    shown(c, room);
    let base = format!("/_matrix/client/v3/user/{}/rooms/{}/tags", api::encode(&c.me), api::encode(room));
    let mut out = Ok(());
    if let Some(a) = add {
        out = c.api.put(&format!("{base}/{a}"), &json!({ "order": 0.5 })).await.map(|_| ());
    }
    for x in remove {
        let r = c.api.delete(&format!("{base}/{x}")).await.map(|_| ());
        // Removing a tag that was never there is no failure.
        if add.is_none() && out.is_ok() {
            out = r;
        }
    }
    if let Err(e) = out {
        c.with_room_mut(room, |r| {
            let Some((before,local))=before else {return};
            if r.rec.account_data.get("m.tag")!=Some(&local) {return}
            match before {
                Some(v) => r.rec.account_data.insert("m.tag".into(), v),
                None => r.rec.account_data.remove("m.tag"),
            };
            r.dirty = true;
        });
        shown(c, room);
        return Err(e);
    }
    Ok(())
}

/// A redaction (a message deleted, a reaction taken back): gone here, then sent.
pub async fn redact(c: &Client, room: &str, id: &str, reason: Option<&str>) -> Result<()> {
    // As it was, to put back: what it said goes with the redaction.
    let before = c.with_room(room, |r| r.find(id).map(|e| e.rec.clone())).flatten();
    {
        let mut q = c.sends.borrow_mut();
        q.taken_back.insert(id.to_owned());
        // A reaction the server took but sync hasn't brought: its echo goes now.
        q.drop_where(|e| e.room == room && matches!(&e.state, crate::timeline::send::State::Sent { event_id } if event_id == id));
    }
    crate::sync::apply_redaction(c, room, id, "local");
    shown(c, room);
    let mut body = json!({});
    if let Some(r) = reason {
        body["reason"] = r.into();
    }
    let path = format!("/_matrix/client/v3/rooms/{}/redact/{}/{}", api::encode(room), api::encode(id), crate::timeline::send::new_txn());
    if let Err(e) = c.api.put(&path, &body).await {
        c.sends.borrow_mut().taken_back.remove(id);
        if let Some(rec) = before {
            c.with_room_mut(room, |r| r.replace(rec));
            let _ = c.persist(crate::store::Batch::default(), false).await;
        }
        shown(c, room);
        return Err(e);
    }
    Ok(())
}
