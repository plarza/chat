//! Sending: each message shows at once as a local echo, and goes out in order, room by room.
//!
//! A room's sends go one at a time, oldest first. One that can't go yet (offline, a server
//! hiccup) is tried again with growing waits and stays "sending"; one the server refuses is
//! "failed", and the next one goes. The echo stays until the server's copy arrives, or the
//! room's history has moved past it. The row keeps its id when the server's copy takes over.
//! Waiting sends are stored, so a reload sends them still: a file's bytes too (up to
//! `STORED_FILE`), as the iPhone closes the engine in the background and a browser may drop a
//! tab, either in the middle of an upload.

use std::collections::BTreeSet;
use std::rc::Rc;

use serde::{Deserialize, Serialize};
use serde_json::{Value, json};

use crate::client::Client;
use crate::error::{Error, Result};
use crate::model::{EvRecord, Event, RoomRecord};
use crate::timeline::item::{Content, Kind, Message, Row, Sending};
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
    /// A file to upload first. Its bytes are stored apart from it (`file`), when not too large.
    #[serde(skip)]
    pub upload: Option<Rc<media::Upload>>,
    /// The stored file's details, to take it up again after a reload.
    #[serde(default)]
    pub file: Option<StoredFile>,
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

/// A file kept in the store for a send, its bytes under `upload:{local_id}` (and `#thumb`).
#[derive(Clone, Debug, Serialize, Deserialize)]
pub struct StoredFile {
    pub local_id: String,
    pub mimetype: String,
    pub filename: String,
    #[serde(default)]
    pub thumb_mime: Option<String>,
}

/// Files up to this size are kept with their send. A larger one goes out only if the engine stays open that long: afterwards its row says that
/// it has failed, and who attached it still has it.
const STORED_FILE: u64 = 128 * 1024 * 1024;

fn file_key(local: &str) -> String {
    format!("upload:{local}")
}

#[derive(Default)]
pub struct Queue {
    /// Nonzero until the cursor transaction has retired matching local echoes.
    pub claimed: u64,
    pub echoes: Vec<Echo>,
    pub running: BTreeSet<String>,
    /// Only the final Matrix PUT can create a message. While it is in flight
    /// neither removing the echo nor aborting a completed upload can undo it.
    submitting: BTreeSet<String>,
    /// Being sent as it was when its turn came: changing the echo wouldn't change it any more.
    pub taken: BTreeSet<String>,
    /// Events redacted here, whose redaction the server hasn't sent back yet: one arriving
    /// meanwhile (a reaction taken back before sync brought it) arrives already gone.
    pub taken_back: BTreeSet<String>,
    /// Sends' files in the store (their local ids).
    pub stored_files: BTreeSet<String>,
}

impl Queue {
    /// Drops the echoes `gone` picks, and the files they were showing from.
    pub fn drop_where(&mut self, mut gone: impl FnMut(&Echo) -> bool) -> usize {
        let before = self.echoes.len();
        self.echoes.retain(|e| !gone(e));
        before - self.echoes.len()
    }
    /// A room sends one at a time. If sync skipped earlier confirmed messages, they
    /// belong in the gap before this one. Their echoes mustn't follow it at the bottom.
    fn arrived(&mut self, room: &str, txn: &str) {
        let Some(found) = self.echoes.iter().find(|e| e.room == room && e.txn == txn) else { return };
        let thread = found.thread.clone();
        let mut before = found.is_message() && !matches!(found.state, State::Failed { .. });
        self.drop_where(|e| {
            if e.room != room || e.thread != thread {
                return false;
            }
            if e.txn == txn {
                before = false;
                return true;
            }
            before && matches!(e.state, State::Sent { .. }) && e.is_message()
        });
    }

    /// Retry after requests already dispatched, keeping the order of those still waiting.
    fn retry(&mut self, index: usize) {
        let room = &self.echoes[index].room;
        let sent = self.echoes.iter().rposition(|e| e.room == *room && matches!(e.state, State::Sent { .. }));
        let active = if self.running.contains(room) {
            self.echoes.iter().position(|e| e.room == *room && e.state == State::Sending)
        } else {
            None
        };
        let e = &mut self.echoes[index];
        e.state = State::Sending;
        e.attempts = 0;
        if let Some(last) = sent.max(active) && last > index {
            self.echoes[index..=last].rotate_left(1);
        }
    }
    fn recover(&mut self) {
        while let Some(i) = self.echoes.iter().rposition(|e| matches!(e.state, State::Failed { recoverable: true, .. })) {
            self.retry(i);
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

/// A local echo's row.
pub fn echo_item(cx: &Ctx, e: &Echo) -> Row {
    let me = &cx.c.me;
    let mut content = echo_content(&cx.room.rec, &e.kind, &e.content, me, e.ts);
    // Until it's uploaded, the file shows from here. One whose bytes are gone still says which it was.
    let uploaded = e.content.get("url").is_some() || e.content.get("file").is_some();
    let local = e.upload.as_ref().map(|u| (&u.local_id, u.thumbnail.is_some()));
    if let Some((id, small)) = local.or(e.file.as_ref().filter(|_| !uploaded).map(|f| (&f.local_id, f.thumb_mime.is_some())))
        && let Content::Media { media, .. } = &mut content
    {
        media.source = json!({ "local": id }).to_string();
        if small {
            media.thumbnail = Some(json!({ "local": format!("{id}#thumb") }).to_string());
        }
    }
    let (name, avatar, _) = timeline::profile(&cx.room.rec, me);
    let event_id = if let State::Sent { event_id } = &e.state { Some(event_id.clone()) } else { None };
    let message = Message {
        txn: Some(e.txn.clone()),
        sender: me.clone(),
        name: name.or_else(|| cx.c.profile.borrow().0.clone()),
        avatar,
        ambiguous: false,
        own: true,
        ts: e.ts,
        edited: false,
        editable: matches!(content, Content::Text { .. }),
        can_reply: event_id.is_some(),
        event_id,
        reactions: vec![],
        read_by: vec![],
        sending: Some(match &e.state {
            State::Sending => Sending::Going(e.progress),
            State::Failed { error, recoverable } => Sending::Failed { error: error.clone(), recoverable: *recoverable },
            State::Sent { .. } => Sending::Sent,
        }),
        reply: crate::model::replied(&e.content).map(|r| timeline::embedded(cx, r)),
        thread_root: e.thread.clone(),
        thread: None,
        shield: None,
        jumbo: false,
        content,
    };
    Row { id: e.id.clone(), kind: Kind::Message(message) }
}

/// What an event will say once it's sent.
fn echo_content(rec: &RoomRecord, kind: &str, content: &Value, me: &str, ts: u64) -> Content {
    let raw = json!({ "type": kind, "content": content, "sender": me, "origin_server_ts": ts, "event_id": "" }).to_string();
    let ev = Event::parse(EvRecord { seq: 0, raw, clear: None, shield: None, utd: None, txn: None, redacted_by: None });
    ev.map_or(Content::Unsupported { kind: kind.to_owned() }, |ev| timeline::content(rec, &ev, None, me))
}

fn changed(c: &Client, room: &str) {
    let mut set = BTreeSet::new();
    set.insert(room.to_owned());
    c.refresh(&set);
}

/// Save the queue in the same transaction as the event or attachment that changed it.
pub fn write_queue(c: &Client, b: &mut crate::store::Batch) -> Result<()> {
    let mut q = c.sends.borrow_mut();
    let stored: Vec<_> = q.echoes.iter().filter(|e| e.upload.is_none() || e.file.is_some() || matches!(e.state, State::Sent { .. })).collect();
    let files: BTreeSet<_> = stored.iter().filter_map(|e| e.file.as_ref().map(|f| f.local_id.clone())).collect();
    b.meta("sends", &stored)?;
    b.meta("send_files", &files)?;
    for id in q.stored_files.difference(&files) {
        b.del_file(&file_key(id));
        b.del_file(&format!("{}#thumb", file_key(id)));
    }
    q.stored_files = files;
    Ok(())
}

async fn save_with(c: &Client, mut b: crate::store::Batch) -> Result<()> {
    write_queue(c, &mut b)?;
    c.store.commit(b, true).await
}

pub async fn save(c: &Client) {
    if let Err(e) = save_with(c, crate::store::Batch::default()).await {
        aza_rt::warn!("couldn't store the queue of sends", why = aza_rt::kind(&e));
    }
}

/// Puts a send in its room's queue: shown now, sent when its turn comes. Answers its txn id.
pub async fn enqueue(c: &Client, room: &str, kind: &str, content: Value, thread: Option<String>, upload: Option<Rc<media::Upload>>) -> Result<String> {
    enqueue_id(c,room,kind,content,thread,upload,None).await
}

/// The UI can assign an ID before crossing the worker/native boundary.
/// Preserve it through durable retries and the server's transaction echo.
pub async fn enqueue_id(c:&Client,room:&str,kind:&str,content:Value,thread:Option<String>,upload:Option<Rc<media::Upload>>,id:Option<&str>)->Result<String>{
    c.require_room(room)?;
    let txn = match id {
        Some(value) if (16..=96).contains(&value.len()) && value.bytes().all(|b|b.is_ascii_alphanumeric() || b==b'-') => value.to_owned(),
        Some(_) => return Err(Error::invalid("Invalid transaction ID")),
        None => new_txn(),
    };
    if c.sends.borrow().echoes.iter().any(|e|e.txn==txn) || c.with_room(room,|r|r.events().iter().rev().any(|e|e.sender==c.me && e.txn_id()==Some(&txn))).unwrap_or(false) {
        return Ok(txn);
    }
    let preview = c.with_room(room, |r| echo_content(&r.rec, kind, &content, &c.me, rt::now_ms()).preview()).unwrap_or_default();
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
        file: None,
        upload,
        attempts: 0,
    };
    let mut b = crate::store::Batch::default();
    let mut echo = echo;
    if let Some(u) = &echo.upload {
        if u.size() <= STORED_FILE {
            b.file(&file_key(&u.local_id), u.data.clone());
            if let Some((t, _)) = &u.thumbnail {
                b.file(&format!("{}#thumb", file_key(&u.local_id)), t.clone());
            }
        }
        echo.file = Some(StoredFile { local_id: u.local_id.clone(), mimetype: u.mimetype.clone(), filename: u.filename.clone(), thumb_mime: u.thumbnail.as_ref().map(|t| t.1.clone()) });
    }
    c.sends.borrow_mut().echoes.push(echo);
    changed(c, room);
    if let Err(error) = save_with(c, b).await {
        aza_rt::warn!("couldn't store the queue of sends", why = aza_rt::kind(&error));
        // Whoever wrote it keeps it, and hears why: here it would be gone with the memory. Unless it's out already, behind another of this chat's.
        let out = {
            let mut q = c.sends.borrow_mut();
            let out = q.submitting.contains(&txn) || !q.echoes.iter().any(|e| e.txn == txn && e.state == State::Sending);
            if !out {
                q.drop_where(|e| e.txn == txn);
            }
            out
        };
        if !out {
            changed(c, room);
            return Err(error);
        }
    }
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
    c.runtime.clone().spawn(async move {
        loop {
            if c.stopped.get() {
                break;
            }
            let next = c.sends.borrow().echoes.iter().find(|e| e.room == room && e.state == State::Sending).cloned();
            let Some(echo) = next else { break };
            c.sends.borrow_mut().taken.insert(echo.txn.clone());
            let result = send_one(&c, &echo).await;
            c.sends.borrow_mut().taken.remove(&echo.txn);
            // Sync or a local cancellation may already have retired the echo.
            if !c.sends.borrow().echoes.iter().any(|e| e.txn == echo.txn) {
                continue;
            }
            match result {
                Ok(event_id) => {
                    // Sync may already have claimed it by transaction id.
                    let mut q = c.sends.borrow_mut();
                    let Some(e) = q.echoes.iter_mut().find(|e| e.txn == echo.txn) else { continue };
                    e.state = State::Sent { event_id };
                    e.progress = None;
                }
                Err(Error::Cancelled) => {
                    c.sends.borrow_mut().drop_where(|e| e.txn == echo.txn);
                }
                // It waits as it is, for the same person to sign in again.
                Err(Error::SignedOut { .. } | Error::NotSignedIn) => break,
                Err(e) if e.is_transient() && echo.attempts < 6 => {
                    let wait = match &e {
                        Error::Server { retry_after_ms: Some(ms), .. } => *ms,
                        _ => (1_000u64 << echo.attempts).min(30_000),
                    };
                    if let Some(x) = c.sends.borrow_mut().echoes.iter_mut().find(|x| x.txn == echo.txn) {
                        x.attempts += 1;
                    }
                    // Cancelling the retry must free the next message now.
                    c.runtime.until(&echo.id, wait, || {
                        !c.sends.borrow().echoes.iter().any(|e| e.txn == echo.txn)
                    }).await;
                }
                Err(e) => {
                    aza_rt::warn!("a send failed", why = aza_rt::kind(&e), status = e.status());
                    if let Some(x) = c.sends.borrow_mut().echoes.iter_mut().find(|x| x.txn == echo.txn) {
                        x.state = State::Failed { error: e.to_string(), recoverable: e.is_transient() };
                        x.progress = None;
                    }
                }
            }
            save(&c).await;
            changed(&c, &room);
        }
        c.sends.borrow_mut().running.remove(&room);
    });
}

async fn send_one(c: &Client, echo: &Echo) -> Result<String> {
    // A chat whose settings haven't come yet (just joined, or being read in again) may be encrypted.
    let encrypted = || c.with_room(&echo.room, |r| r.rec.encryption()).flatten();
    c.runtime.until(&echo.room, 30_000, || encrypted().is_some()).await;
    let encrypted = encrypted().ok_or_else(|| Error::Network("Waiting for the chat".into()))?;
    let mut content = echo.content.clone();
    // Uploaded already (before a failed send, or a reload): it isn't again.
    let uploaded = content.get("url").is_some() || content.get("file").is_some();
    if let Some(up) = echo.upload.as_ref().filter(|_| !uploaded) {
        content = media::upload_for_send(c, echo, up, encrypted).await?;
        if let Some(e) = c.sends.borrow_mut().echoes.iter_mut().find(|e| e.txn == echo.txn) {
            e.content = content.clone();
            e.progress = None;
        }
        save(c).await;
    }
    let (kind, body) = if encrypted { ("m.room.encrypted".to_owned(), crypto::encrypt(c, &echo.room, &echo.kind, &content).await?) } else { (echo.kind.clone(), content) };
    let path = format!("/_matrix/client/v3/rooms/{}/send/{}/{}", api::encode(&echo.room), api::encode(&kind), api::encode(&echo.txn));
    {
        let mut queue = c.sends.borrow_mut();
        // The user may have cancelled while we uploaded, saved or encrypted.
        if !queue.echoes.iter().any(|e| e.txn == echo.txn) {
            return Err(Error::Cancelled);
        }
        queue.submitting.insert(echo.txn.clone());
    }
    let response = c.api.put(&path, &body).await;
    c.sends.borrow_mut().submitting.remove(&echo.txn);
    let v = response?;
    v["event_id"].as_str().map(str::to_owned).ok_or_else(|| Error::invalid("The server's answer had no event id"))
}

/// Tries a failed send again.
pub async fn retry(c: &Client, room: &str, id: &str) -> Result<()> {
    {
        let mut q = c.sends.borrow_mut();
        let i = q.echoes.iter().position(|e| e.room == room && (e.id == id || e.txn == id) && matches!(e.state, State::Failed { .. }))
            .ok_or_else(|| Error::invalid("Nothing to send again"))?;
        if q.echoes[i].file.is_some() && q.echoes[i].upload.is_none() {
            return Err(Error::invalid("The file has gone. Attach it again."));
        }
        q.retry(i);
    }
    changed(c, room);
    save(c).await;
    drive(c, room);
    Ok(())
}

/// Drops a send that hasn't gone yet. False when it has (or is going).
pub async fn cancel(c: &Client, room: &str, id: &str) -> Result<bool> {
    {
        let mut queue = c.sends.borrow_mut();
        let Some(index) = queue.echoes.iter().position(|e| e.room == room && (e.id == id || e.txn == id)) else {
            return Ok(false);
        };
        let echo = &queue.echoes[index];
        if matches!(echo.state, State::Sent { .. }) || queue.submitting.contains(&echo.txn) {
            return Ok(false);
        }
        if let Some(upload) = &echo.upload {
            upload.cancel();
        }
        let removed = queue.echoes.remove(index);
        c.runtime.signal(&removed.id);
    }
    changed(c, room);
    // This call can be the last action before iOS suspends or a tab closes.
    // Persist the removal and delete the attachment bytes in one transaction.
    save_with(c, crate::store::Batch::default()).await?;
    Ok(true)
}

/// Events about to be placed in `room`'s history: those this device sent take over their
/// echoes, which go, so each shows once, in the row its echo had. Sync matches its own by
/// transaction id; this also finds one that came another way (a page back filling a hole).
pub fn claim(c: &Client, room: &str, recs: &mut [EvRecord]) -> bool {
    let mut q = c.sends.borrow_mut();
    if recs.is_empty() || !q.echoes.iter().any(|e| e.room == room) {
        return false;
    }
    // A page back is newest first. Match the entire page before retiring any echoes.
    for rec in recs.iter_mut() {
        if rec.txn.is_none() && let Some(id) = crate::sync::event_id_of(&rec.raw) {
            rec.txn = q.echoes.iter().find(|e| e.room == room && matches!(&e.state, State::Sent { event_id } if *event_id == id)).map(|e| e.txn.clone());
        }
    }
    let before = q.echoes.len();
    for txn in recs.iter().filter_map(|r| r.txn.as_deref()) {
        q.arrived(room, txn);
    }
    if q.echoes.len() == before { return false }
    q.claimed+=1;
    true
}

/// A live event already has a decoded ID and sender-checked transaction ID.
pub fn claim_live(c:&Client,room:&str,events:&mut [crate::model::Event]) {
    let mut q=c.sends.borrow_mut();
    if q.echoes.is_empty() { return }
    for e in &mut *events {
        if e.sender==c.me && e.rec.txn.is_none() {
            e.rec.txn=q.echoes.iter().find(|echo|echo.room==room && matches!(&echo.state,State::Sent{event_id} if *event_id==e.event_id)).map(|e|e.txn.clone());
        }
    }
    let before=q.echoes.len();
    for txn in events.iter().filter_map(|e|e.rec.txn.as_deref()) { q.arrived(room,txn); }
    if q.echoes.len()!=before {q.claimed+=1;}
}

/// Read the outbox alongside the account and room records. A read error
/// must never be mistaken for an empty queue and written back as one.
pub async fn load(store: &crate::store::Store) -> Result<Queue> {
    let (echoes, files) = futures_util::try_join!(
        store.meta::<Vec<Echo>>("sends"),
        store.meta::<BTreeSet<String>>("send_files")
    )?;
    Ok(Queue {
        echoes: echoes.unwrap_or_default(),
        stored_files: files.unwrap_or_default(),
        ..Default::default()
    })
}

/// Restores stored sends after a start: waiting ones go again.
pub async fn restore(c: &Client) -> Result<()> {
    let mut queue = c.sends.take();
    if queue.echoes.is_empty() && queue.stored_files.is_empty() {
        return Ok(());
    }
    queue.recover();

    // Sync may have stored the server's copy since the queue was last
    // saved. Look up all confirmed ids in a room together, before fetching
    // any large uploads that these acknowledgements will retire.
    let mut sent = std::collections::BTreeMap::<String, Vec<(String, String)>>::new();
    for e in &queue.echoes {
        if let State::Sent { event_id } = &e.state {
            sent.entry(e.room.clone()).or_default().push((event_id.clone(), e.txn.clone()));
        }
    }
    for (room, entries) in sent {
        let gone = !c.room_exists(&room);
        if !gone {
            crate::history::imported(c, &room).await?;
        }
        let positions = if gone {
            Default::default()
        } else {
            c.store.positions(&room, entries.iter().map(|(id, _)| id.clone()).collect()).await?
        };
        for (id, txn) in entries {
            if gone || positions.contains_key(&id) {
                queue.arrived(&room, &txn);
            }
        }
    }
    for e in &mut queue.echoes {
        let Some(f) = e.file.clone() else { continue };
        let data = c.store.file(&file_key(&f.local_id)).await?;
        let uploaded = e.content.get("url").is_some() || e.content.get("file").is_some();
        let Some(data) = data else {
            if uploaded {
                e.file = None;
            } else if e.state == State::Sending {
                e.state = State::Failed { error: "The file has gone. Attach it again.".into(), recoverable: false };
            }
            continue;
        };
        let thumbnail = match &f.thumb_mime {
            Some(m) => c.store.file(&format!("{}#thumb", file_key(&f.local_id))).await?.map(|t| (t.into(), m.clone())),
            None => None,
        };
        let data = data.into();
        let up = media::Upload { local_id: f.local_id.clone(), data, mimetype: f.mimetype.clone(), filename: f.filename.clone(), thumbnail, cancelled: std::cell::Cell::new(false) };
        if !uploaded && e.state == State::Sending {
            e.progress = Some((0, up.size()));
        }
        e.upload = Some(Rc::new(up));
    }
    let rooms: BTreeSet<String> = queue.echoes.iter().filter(|e| e.state == State::Sending).map(|e| e.room.clone()).collect();
    *c.sends.borrow_mut() = queue;
    save(c).await;
    for r in rooms {
        drive(c, &r);
    }
    Ok(())
}

/// Back online, or awake: sends the network stopped go again.
pub fn resume(c: &Client) {
    let rooms: BTreeSet<String> = {
        let mut q = c.sends.borrow_mut();
        q.recover();
        q.echoes.iter().filter(|e| e.state == State::Sending).map(|e| e.room.clone()).collect()
    };
    for r in rooms {
        changed(c, &r);
        drive(c, &r);
    }
}

/// Waits for a send's event id (to react to or edit a message still going out).
pub async fn event_id_of(c: &Client, room: &str, id: &str) -> Result<String> {
    let status=||c.sends.borrow().echoes.iter().find(|e| e.room==room && (e.id==id || e.txn==id)).map(|e|e.state.clone());
    c.runtime.until(room,30_000,||!matches!(status(),Some(State::Sending))).await;
    match status() {
        Some(State::Sent{event_id})=>return Ok(event_id),
        Some(State::Failed{error,..})=>return Err(Error::invalid(error)),
        Some(State::Sending)=>return Err(Error::invalid("The message is still sending")),
        None=>{}
    }
    // Gone from the queue: it arrived, and the timeline has it under its txn.
    let txn = id.strip_prefix("txn:").unwrap_or(id);
    c.with_room(room, |r| r.events().iter().rev().find(|e| e.txn_id() == Some(txn)).map(|e| e.event_id.clone()))
        .flatten()
        .ok_or_else(|| Error::invalid("That message isn't there"))
}

#[test]
fn a_skipped_send_does_not_follow_a_later_one() {
    // All the messages say the same thing.
    let echo = |txn: &str, state: State| -> Echo {
        serde_json::from_value(json!({
            "id": format!("txn:{txn}"), "txn": txn, "room": "chat", "ts": 1, "state": state,
            "kind": "m.room.message", "content": { "body": "ok" }, "preview": "ok"
        })).unwrap()
    };
    let sent = |txn: &str| echo(txn, State::Sent { event_id: format!("${txn}") });
    let failed = |txn: &str, recoverable| echo(txn, State::Failed { error: "offline".into(), recoverable });
    let echoes = vec![
        sent("skipped"), failed("retry", true), failed("failed", false),
        Echo { room: "elsewhere".into(), ..sent("other") },
        Echo { thread: Some("thread".into()), ..sent("reply") },
        Echo { kind: "m.reaction".into(), ..sent("reaction") },
        sent("seen"), sent("later"), echo("pending", State::Sending),
    ];
    let mut q = Queue { echoes, running: BTreeSet::from(["chat".into()]), ..Default::default() };
    q.recover();
    q.arrived("chat", "seen");
    q.arrived("chat", "skipped"); // Its server copy arrived late.
    let ids = |q: &Queue| q.echoes.iter().map(|e| e.txn.clone()).collect::<Vec<_>>();
    assert_eq!(ids(&q), ["failed", "other", "reply", "reaction", "later", "pending", "retry"]);
    q.arrived("chat", "pending"); // Sync won the race with the HTTP response.
    assert_eq!(ids(&q), ["failed", "other", "reply", "reaction", "retry"]);

    let echoes = vec![failed("one", true), failed("two", true), echo("three", State::Sending)];
    let mut q = Queue { echoes, ..Default::default() };
    q.recover();
    assert_eq!(ids(&q), ["one", "two", "three"]);
}
