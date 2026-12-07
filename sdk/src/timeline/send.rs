//! Sending: each message shows at once as a local echo, and goes out in order, room by room.
//!
//! A room's sends go one at a time, oldest first. One that can't go yet (offline, a server
//! hiccup) is tried again with growing waits and stays "sending"; one the server refuses is
//! "failed", and the next one goes. The echo stays until the server's copy arrives by sync,
//! whichever comes first of that and the send's answer: the row keeps its id throughout.
//! Waiting sends are stored, so a reload sends them still.

use std::collections::BTreeSet;
use std::rc::Rc;

use serde::{Deserialize, Serialize};
use serde_json::{Map, Value, json};

use crate::client::Client;
use crate::error::{Error, Result};
use crate::model::{EvRecord, Event};
use crate::timeline::{self, Ctx};
use crate::{api, crypto, rt, media};

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub enum State {
    Sending,
    Failed { error: String, recoverable: bool },
    Sent { event_id: String },
}

#[derive(Clone, Debug, Serialize, Deserialize)]
pub struct Echo {
    pub id: String,
    pub txn: String,
    pub room: String,
    #[serde(default)]
    pub thread: Option<String>,
    pub kind: String,
    pub content: Value,
    pub ts: u64,
    pub state: State,
    pub preview: String,
    /// Uploading: (sent, total) bytes.
    #[serde(skip)]
    pub progress: Option<(u64, u64)>,
    /// A file to upload first (not stored: it's gone after a reload).
    #[serde(skip)]
    pub upload: Option<Rc<media::Upload>>,
    #[serde(default)]
    pub attempts: u32,
}

impl Echo {
    /// A row of its own in the timeline, rather than something folded onto one (a reaction, a
    /// poll vote, an edit).
    pub fn is_message(&self) -> bool {
        !crate::timeline::folded(&self.kind) && self.content["m.relates_to"]["rel_type"] != "m.replace"
    }
}

#[derive(Default)]
pub struct Queue {
    pub echoes: Vec<Echo>,
    pub running: BTreeSet<String>,
    /// Sends that arrived by sync before their answer: (txn, event id).
    pub arrived_early: Vec<(String, String)>,
    /// Events redacted here, whose redaction the server hasn't sent back yet: one arriving
    /// meanwhile (a reaction taken back before sync brought it) arrives already gone.
    pub taken_back: BTreeSet<String>,
}

impl Queue {
    pub fn echoes(&self, room: &str, thread: Option<&str>) -> Vec<Echo> {
        self.echoes.iter().filter(|e| e.room == room && e.thread.as_deref() == thread).cloned().collect()
    }
    /// Drops the echoes `gone` picks, and the files they were showing from.
    pub fn drop_where(&mut self, gone: impl Fn(&Echo) -> bool) -> usize {
        let before = self.echoes.len();
        self.echoes.retain(|e| {
            let drop = gone(e);
            if drop && let Some(u) = &e.upload {
                media::forget_local(&u.local_id);
            }
            !drop
        });
        before - self.echoes.len()
    }
    /// The server's copy of a send arrived: its echo is done.
    pub fn arrived(&mut self, room: &str, txn: &str, event_id: &str) {
        if self.drop_where(|e| e.room == room && e.txn == txn) == 0 {
            self.arrived_early.push((txn.to_owned(), event_id.to_owned()));
        }
    }
    /// When the room's newest waiting send was made (0: none).
    /// When something was last said here: a reaction on its way doesn't move the chat up.
    pub fn newest_ts(&self, room: &str) -> u64 {
        self.echoes.iter().filter(|e| e.room == room && e.thread.is_none() && e.is_message()).map(|e| e.ts).max().unwrap_or(0)
    }
    /// The sends that are rows of their own: messages, not what folds onto one (a reaction, a
    /// deletion, a poll vote).
    pub fn messages(&self, room: &str, thread: Option<&str>) -> Vec<Echo> {
        self.echoes.iter().filter(|e| e.room == room && e.thread.as_deref() == thread && e.is_message()).cloned().collect()
    }
    /// What's on its way out that folds onto another message (reactions, edits, poll votes), as
    /// events to fold: from the tap until sync brings the server's copy (which replaces it), so
    /// it never blinks out, or shows as a row of its own, in between.
    pub fn pending_folds(&self, room: &str, me: &str) -> Vec<crate::model::Ev> {
        self.echoes
            .iter()
            .filter(|e| e.room == room && !e.is_message() && matches!(e.state, State::Sending | State::Sent { .. }))
            .filter_map(|e| {
                let id = match &e.state {
                    State::Sent { event_id } => event_id.as_str(),
                    _ => e.id.as_str(),
                };
                let raw = json!({ "type": e.kind, "content": e.content, "sender": me, "origin_server_ts": e.ts, "event_id": id }).to_string();
                Event::parse(EvRecord { seq: 0, raw, clear: None, shield: None, utd: None, txn: Some(e.txn.clone()), redacted_by: None }).map(Rc::new)
            })
            .collect()
    }
    /// Your reaction with `key` on `target`, on its way out.
    pub fn pending_reaction(&self, room: &str, target: &str, key: &str) -> Option<&Echo> {
        self.echoes.iter().find(|e| {
            e.room == room && e.kind == "m.reaction" && matches!(e.state, State::Sending | State::Sent { .. }) && e.content["m.relates_to"]["event_id"] == target && e.content["m.relates_to"]["key"] == key
        })
    }
    pub fn find(&self, id: &str) -> Option<&Echo> {
        self.echoes.iter().find(|e| e.id == id || e.txn == id)
    }
}

pub fn new_txn() -> String {
    let mut b = [0u8; 12];
    getrandom::fill(&mut b).expect("random numbers");
    format!("c{}{}", rt::now_ms(), b.iter().map(|x| format!("{x:02x}")).collect::<String>())
}

/// A local echo as a `TEvent`.
pub fn echo_item(cx: &Ctx, e: &Echo) -> Value {
    let me = &cx.c.me;
    let raw = json!({ "type": e.kind, "content": e.content, "sender": me, "origin_server_ts": e.ts, "event_id": "" }).to_string();
    let ev = Event::parse(EvRecord { seq: 0, raw, clear: None, shield: None, utd: None, txn: Some(e.txn.clone()), redacted_by: None });
    let mut t = ev.as_ref().map(|ev| timeline::content(&cx.room.rec, ev, None, me)).unwrap_or(Value::Null);
    if let Some(u) = &e.upload
        && t["type"] == "media"
    {
        // Until it's uploaded, the file shows from here.
        t["media"]["source"] = json!({ "local": u.local_id }).to_string().into();
        if u.thumbnail.is_some() {
            t["media"]["thumbnail"] = json!({ "local": format!("{}#thumb", u.local_id) }).to_string().into();
        }
    }
    let (name, avatar, _) = timeline::profile(&cx.room.rec, me);
    let mut v = Map::new();
    v.insert("kind".into(), "event".into());
    v.insert("id".into(), e.id.clone().into());
    if let State::Sent { event_id } = &e.state {
        v.insert("eventId".into(), event_id.clone().into());
    }
    v.insert("txnId".into(), e.txn.clone().into());
    v.insert("senderId".into(), me.clone().into());
    if let Some(n) = name.or_else(|| cx.c.profile.borrow().0.clone()) {
        v.insert("senderName".into(), n.into());
    }
    if let Some(a) = avatar {
        v.insert("senderAvatar".into(), a.into());
    }
    v.insert("isOwn".into(), true.into());
    v.insert("ts".into(), e.ts.into());
    let editable = t["type"] == "text";
    v.insert("content".into(), t);
    v.insert("edited".into(), false.into());
    v.insert("editable".into(), editable.into());
    v.insert("canReply".into(), matches!(e.state, State::Sent { .. }).into());
    v.insert("reactions".into(), json!([]));
    v.insert("readBy".into(), json!([]));
    let send = match &e.state {
        State::Sending => match e.progress {
            Some((cur, total)) => json!({ "state": "sending", "progress": { "current": cur, "total": total } }),
            None => json!({ "state": "sending" }),
        },
        State::Failed { error, recoverable } => json!({ "state": "failed", "error": error, "recoverable": recoverable }),
        State::Sent { .. } => json!({ "state": "sent" }),
    };
    v.insert("send".into(), send);
    if let Some(r) = e.content["m.relates_to"]["m.in_reply_to"]["event_id"].as_str() {
        v.insert("replyTo".into(), timeline::embedded(cx, r));
    }
    if let Some(t) = &e.thread {
        v.insert("threadRoot".into(), t.clone().into());
    }
    v.insert("isLocal".into(), true.into());
    Value::Object(v)
}

fn changed(c: &Client, room: &str) {
    let mut set = BTreeSet::new();
    set.insert(room.to_owned());
    c.refresh(&set);
}

async fn save(c: &Client) {
    let stored: Vec<Echo> = c.sends.borrow().echoes.iter().filter(|e| e.upload.is_none() && !matches!(e.state, State::Sent { .. })).cloned().collect();
    let mut b = crate::store::Batch::default();
    if b.meta("sends", &stored).is_ok() {
        let _ = c.store.commit(b, true).await;
    }
}

/// Puts a send in its room's queue: shown now, sent when its turn comes. Answers its txn id.
pub async fn enqueue(c: &Client, room: &str, kind: &str, content: Value, thread: Option<String>, upload: Option<Rc<media::Upload>>) -> Result<String> {
    c.require_room(room)?;
    let txn = new_txn();
    let preview = {
        let raw = json!({ "type": kind, "content": content, "sender": c.me, "origin_server_ts": rt::now_ms(), "event_id": "" }).to_string();
        let rec = c.with_room(room, |r| r.rec.clone()).unwrap_or_default();
        Event::parse(EvRecord { seq: 0, raw, clear: None, shield: None, utd: None, txn: None, redacted_by: None })
            .map(|ev| timeline::preview_of(&timeline::content(&rec, &ev, None, &c.me)))
            .unwrap_or_default()
    };
    let echo = Echo {
        id: format!("txn:{txn}"),
        txn: txn.clone(),
        room: room.to_owned(),
        thread,
        kind: kind.to_owned(),
        content,
        ts: rt::now_ms(),
        state: State::Sending,
        preview,
        progress: upload.as_ref().map(|u| (0, u.size())),
        upload,
        attempts: 0,
    };
    c.sends.borrow_mut().echoes.push(echo);
    changed(c, room);
    save(c).await;
    drive(c, room);
    Ok(txn)
}

/// Sends a room's queue, oldest first, if it isn't already going.
pub fn drive(c: &Client, room: &str) {
    if !c.sends.borrow_mut().running.insert(room.to_owned()) {
        return;
    }
    let c = c.clone();
    let room = room.to_owned();
    rt::spawn(async move {
        loop {
            if c.stopped.get() {
                break;
            }
            let next = c.sends.borrow().echoes.iter().find(|e| e.room == room && e.state == State::Sending).cloned();
            let Some(echo) = next else { break };
            match send_one(&c, &echo).await {
                Ok(event_id) => {
                    {
                        let mut q = c.sends.borrow_mut();
                        let early = q.arrived_early.iter().position(|(t, _)| *t == echo.txn);
                        if let Some(i) = early {
                            q.arrived_early.remove(i);
                            q.drop_where(|e| e.txn == echo.txn);
                        } else if let Some(e) = q.echoes.iter_mut().find(|e| e.txn == echo.txn) {
                            e.state = State::Sent { event_id: event_id.clone() };
                            e.progress = None;
                        }
                    }
                    // Sync may not carry it back soon (a room you're not subscribed to): after a
                    // while, the echo goes anyway, its event fetched into the timeline.
                    let (c2, room2, txn) = (c.clone(), room.clone(), echo.txn.clone());
                    rt::spawn(async move {
                        rt::sleep(15_000).await;
                        let still = c2.sends.borrow().echoes.iter().any(|e| e.txn == txn);
                        if still {
                            c2.sends.borrow_mut().drop_where(|e| e.txn == txn);
                            let _ = crate::timeline::relations::fetch_into_timeline(&c2, &room2, &event_id, Some(&txn)).await;
                            changed(&c2, &room2);
                        }
                    });
                }
                Err(Error::Cancelled) => {
                    c.sends.borrow_mut().drop_where(|e| e.txn == echo.txn);
                }
                Err(e) if e.is_transient() && echo.attempts < 6 => {
                    let wait = match &e {
                        Error::Server { retry_after_ms: Some(ms), .. } => *ms,
                        _ => (1_000u64 << echo.attempts).min(30_000),
                    };
                    if let Some(x) = c.sends.borrow_mut().echoes.iter_mut().find(|x| x.txn == echo.txn) {
                        x.attempts += 1;
                    }
                    rt::sleep(wait).await;
                }
                Err(e) => {
                    rt::warn(&format!("[send] failed in {room}: {e}"));
                    if let Some(x) = c.sends.borrow_mut().echoes.iter_mut().find(|x| x.txn == echo.txn) {
                        x.state = State::Failed { error: e.to_string(), recoverable: e.is_transient() };
                        x.progress = None;
                    }
                }
            }
            changed(&c, &room);
            save(&c).await;
        }
        c.sends.borrow_mut().running.remove(&room);
    });
}

async fn send_one(c: &Client, echo: &Echo) -> Result<String> {
    let mut content = echo.content.clone();
    if let Some(up) = &echo.upload {
        content = media::upload_for_send(c, echo, up).await?;
        if let Some(e) = c.sends.borrow_mut().echoes.iter_mut().find(|e| e.txn == echo.txn) {
            e.content = content.clone();
        }
    }
    let encrypted = c.with_room(&echo.room, |r| r.rec.is_encrypted()).unwrap_or(false);
    let (kind, body) = if encrypted { ("m.room.encrypted".to_owned(), crypto::encrypt(c, &echo.room, &echo.kind, &content).await?) } else { (echo.kind.clone(), content) };
    let path = format!("/_matrix/client/v3/rooms/{}/send/{}/{}", api::encode(&echo.room), api::encode(&kind), api::encode(&echo.txn));
    let v = c.api.put(&path, &body).await?;
    v["event_id"].as_str().map(str::to_owned).ok_or_else(|| Error::invalid("The server's answer had no event id"))
}

/// Tries a failed send again.
pub fn retry(c: &Client, room: &str, id: &str) -> Result<()> {
    {
        let mut q = c.sends.borrow_mut();
        let e = q.echoes.iter_mut().find(|e| e.room == room && (e.id == id || e.txn == id)).ok_or_else(|| Error::invalid("Nothing to send again"))?;
        e.state = State::Sending;
        e.attempts = 0;
    }
    changed(c, room);
    drive(c, room);
    Ok(())
}

/// Drops a send that hasn't gone yet. False when it has (or is going).
pub fn cancel(c: &Client, room: &str, id: &str) -> bool {
    let removed = {
        let mut q = c.sends.borrow_mut();
        let sending_now = q.running.contains(room) && q.echoes.iter().find(|e| e.room == room && e.state == State::Sending).is_some_and(|e| e.id == id || e.txn == id);
        if sending_now {
            if let Some(u) = q.echoes.iter().find(|e| e.id == id || e.txn == id).and_then(|e| e.upload.clone()) {
                u.cancel();
                return true;
            }
            return false;
        }
        q.drop_where(|e| e.room == room && (e.id == id || e.txn == id) && !matches!(e.state, State::Sent { .. })) > 0
    };
    if removed {
        changed(c, room);
    }
    removed
}

/// Restores stored sends after a start: waiting ones go again.
pub async fn restore(c: &Client) {
    let stored: Vec<Echo> = c.store.meta("sends").await.ok().flatten().unwrap_or_default();
    let rooms: BTreeSet<String> = stored.iter().map(|e| e.room.clone()).collect();
    c.sends.borrow_mut().echoes = stored;
    for r in rooms {
        drive(c, &r);
    }
}

/// Waits for a send's event id (to react to or edit a message still going out).
pub async fn event_id_of(c: &Client, room: &str, id: &str) -> Result<String> {
    for _ in 0..300 {
        let state = c.sends.borrow().echoes.iter().find(|e| e.room == room && (e.id == id || e.txn == id)).map(|e| e.state.clone());
        match state {
            Some(State::Sent { event_id }) => return Ok(event_id),
            Some(State::Failed { error, .. }) => return Err(Error::invalid(error)),
            Some(State::Sending) => rt::sleep(100).await,
            None => break,
        }
    }
    // Gone from the queue: it arrived, and the timeline has it under its txn.
    let txn = id.strip_prefix("txn:").unwrap_or(id);
    c.with_room(room, |r| r.events().iter().rev().find(|e| e.txn_id() == Some(txn)).map(|e| e.event_id.clone()))
        .flatten()
        .ok_or_else(|| Error::invalid("That message isn't there"))
}
