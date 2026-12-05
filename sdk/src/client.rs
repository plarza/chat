//! One signed-in account: its API, store, crypto machine, rooms, and what the UI is shown.

use std::cell::{Cell, RefCell};
use std::collections::{BTreeMap, BTreeSet, HashMap};
use std::rc::Rc;

use matrix_sdk_crypto::OlmMachine;
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};

use crate::api::Api;
use crate::error::{Error, Result};
use crate::model::{EvRecord, Event, Ev, RoomRecord};
use crate::store::{Batch, Store};
use crate::{diff, js, room, timeline};

/// A room in memory: its record, and its newest events once they're needed.
pub struct RoomState {
    pub rec: RoomRecord,
    /// The stored tail of its timeline, oldest first (`None` until loaded).
    pub events: Option<Vec<Ev>>,
    pub typing: Vec<String>,
    /// Its record changed since it was last stored.
    pub dirty: bool,
    /// Events to store with the next commit.
    pub unsaved: Vec<EvRecord>,
}

impl RoomState {
    pub fn new(rec: RoomRecord) -> Self {
        RoomState { rec, events: None, typing: vec![], dirty: false, unsaved: vec![] }
    }
    pub fn events(&self) -> &[Ev] {
        self.events.as_deref().unwrap_or(&[])
    }
    pub fn find(&self, event_id: &str) -> Option<&Ev> {
        self.events().iter().rev().find(|e| e.event_id == event_id)
    }
    /// Replaces an event (same seq) with a new version of its record.
    pub fn replace(&mut self, rec: EvRecord) -> Option<Ev> {
        let ev = Rc::new(Event::parse(rec.clone())?);
        let events = self.events.as_mut()?;
        let i = events.iter().position(|e| e.rec.seq == rec.seq)?;
        events[i] = ev.clone();
        self.unsaved.push(rec);
        Some(ev)
    }
}

/// Where sync is: persisted with each response it applies.
#[derive(Clone, Debug, Default, Serialize, Deserialize)]
pub struct SyncPos {
    pub pos: Option<String>,
    pub to_device_since: Option<String>,
    /// How many rooms the list has, as last told.
    pub list_count: u64,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Status {
    pub sync: &'static str,
    pub syncing: bool,
    pub error: Option<String>,
}

/// An open timeline (a room's, or a thread's) and the items it last showed.
pub struct View {
    pub room: String,
    pub thread: Option<String>,
    /// Around an event (`at:<id>`), or the room's pinned messages (`pinned`).
    pub special: Option<String>,
    pub items: Vec<diff::Item>,
    pub pagination: &'static str,
    /// How many of the room's newest timeline events it shows (grows as it paginates).
    pub window: usize,
}

pub struct Inner {
    pub api: Rc<Api>,
    pub store: Store,
    pub olm: OlmMachine,
    pub me: String,
    pub device: String,
    pub rooms: RefCell<HashMap<String, RoomState>>,
    /// Global account data, by type.
    pub account: RefCell<BTreeMap<String, Value>>,
    pub sync: RefCell<SyncPos>,
    pub status: RefCell<Status>,
    pub emitter: js_sys::Function,
    pub views: RefCell<BTreeMap<String, View>>,
    /// The room list as last shown: ordered ids, and each summary's JSON.
    pub list: RefCell<(Vec<diff::Item>, HashMap<String, String>)>,
    pub list_loaded: Cell<bool>,
    pub stopped: Cell<bool>,
    /// Rooms the UI has open: subscribed with a bigger timeline.
    pub subscribed: RefCell<BTreeSet<String>>,
    pub crypto_busy: Cell<bool>,
    pub crypto_again: Cell<bool>,
    /// Sends waiting or failed, per room: their local echoes.
    pub sends: RefCell<crate::send::Queue>,
    pub profile: RefCell<(Option<String>, Option<String>)>,
    /// Background fetches of rooms' latest messages, queued.
    pub backfills: RefCell<(Vec<String>, BTreeSet<String>, bool)>,
    /// Events fetched outside the timelines (quotes, thread roots, pins); `None`: not there.
    pub fetched: RefCell<HashMap<String, Option<Ev>>>,
    pub fetching: RefCell<BTreeSet<String>>,
    /// Windows around an event, and pinned messages, by view key.
    pub detached: RefCell<HashMap<String, crate::paginate::Detached>>,
    /// Threads' replies fetched from the server, by root.
    pub threads: RefCell<HashMap<String, crate::paginate::ThreadPages>>,
    /// One encryption at a time: room keys are shared in order.
    pub encrypting: async_lock::Mutex<()>,
    pub verification: RefCell<crate::verify::Current>,
    pub qr: RefCell<Option<Vec<u8>>>,
    pub spaces_json: RefCell<Option<String>>,
    pub crypto_state: RefCell<String>,
    pub searches: RefCell<BTreeSet<String>>,
    pub recovery: RefCell<crate::recovery::State>,
    /// Rooms a call widget watches: their new events are passed on as they come.
    pub watched: RefCell<BTreeSet<String>>,
}

pub type Client = Rc<Inner>;

impl Inner {
    /// Sends `payload` (JSON text) on `topic`. `kind`: "snapshot" replaces what late subscribers
    /// get; "delta" goes to subscribers only; "event" is neither kept nor applied.
    pub fn emit(&self, topic: &str, kind: &str, payload: &str) {
        let _ = self.emitter.call3(&wasm_bindgen::JsValue::NULL, &topic.into(), &kind.into(), &payload.into());
    }

    pub fn set_status(&self, sync: &'static str, syncing: bool, error: Option<String>) {
        let next = Status { sync, syncing, error };
        if *self.status.borrow() == next {
            return;
        }
        *self.status.borrow_mut() = next;
        self.emit_session();
    }

    pub fn emit_session(&self) {
        let s = self.status.borrow().clone();
        let (name, avatar) = self.profile.borrow().clone();
        let v = json!({
            "status": if s.error.is_some() && s.sync == "terminated" { "error" } else { "ready" },
            "userId": self.me,
            "deviceId": self.device,
            "homeserver": self.api.hs,
            "displayName": name,
            "avatarUrl": avatar,
            "sync": s.sync,
            "syncing": s.syncing,
            "error": s.error,
        });
        self.emit("session", "snapshot", &v.to_string());
    }

    pub fn room_exists(&self, id: &str) -> bool {
        self.rooms.borrow().contains_key(id)
    }

    pub fn with_room<T>(&self, id: &str, f: impl FnOnce(&RoomState) -> T) -> Option<T> {
        self.rooms.borrow().get(id).map(f)
    }

    pub fn with_room_mut<T>(&self, id: &str, f: impl FnOnce(&mut RoomState) -> T) -> Option<T> {
        self.rooms.borrow_mut().get_mut(id).map(f)
    }

    pub fn require_room(&self, id: &str) -> Result<()> {
        if self.room_exists(id) { Ok(()) } else { Err(Error::invalid(format!("Unknown room {id}"))) }
    }

    /// Loads a room's newest stored events, once.
    pub async fn ensure_loaded(self: &Rc<Self>, id: &str) -> Result<()> {
        let (need, next) = match self.with_room(id, |r| (r.events.is_none(), r.rec.next_seq)) {
            Some(v) => v,
            None => return Ok(()),
        };
        if !need {
            return Ok(());
        }
        let records = self.store.events_before(id, next, 300).await?;
        let mut utds = Vec::new();
        self.with_room_mut(id, |r| {
            if r.events.is_some() {
                return; // loaded meanwhile
            }
            let evs: Vec<Ev> = records.into_iter().filter_map(|rec| Event::parse(rec).map(Rc::new)).collect();
            utds.extend(evs.iter().filter(|e| e.rec.utd.is_some()).map(|e| e.rec.seq));
            r.events = Some(evs);
        });
        if !utds.is_empty() {
            crate::crypto::retry_seqs(self, id, &utds).await;
        }
        Ok(())
    }

    /// Writes what changed (rooms marked dirty, events not yet stored, and `extra`) as one.
    pub async fn persist(&self, mut batch: Batch, durable: bool) -> Result<()> {
        {
            let mut rooms = self.rooms.borrow_mut();
            for r in rooms.values_mut() {
                if !r.unsaved.is_empty() {
                    crate::search::add(&r.rec.id, &r.unsaved);
                }
                for ev in r.unsaved.drain(..) {
                    batch.event(&self.store, &r.rec.id, &ev)?;
                }
                if r.dirty {
                    r.dirty = false;
                    batch.room(&self.store, &r.rec)?;
                }
            }
        }
        if batch.is_empty() {
            return Ok(());
        }
        self.store.commit(batch, durable).await
    }

    /// Shows the UI what changed in these rooms: the room list and their open timelines.
    pub fn refresh(self: &Rc<Self>, changed: &BTreeSet<String>) {
        if changed.is_empty() {
            return;
        }
        room::refresh_list(self, changed);
        let keys: Vec<String> = self.views.borrow().iter().filter(|(_, v)| changed.contains(&v.room)).map(|(k, _)| k.clone()).collect();
        for k in keys {
            timeline::refresh(self, &k);
        }
    }

    pub fn account_data(&self, kind: &str) -> Option<Value> {
        self.account.borrow().get(kind).cloned()
    }

    pub fn ignored(&self) -> BTreeSet<String> {
        self.account_data("m.ignored_user_list")
            .and_then(|v| v.get("ignored_users").and_then(Value::as_object).map(|o| o.keys().cloned().collect()))
            .unwrap_or_default()
    }

    /// The rooms `m.direct` names as DMs, and with whom.
    pub fn direct(&self) -> HashMap<String, String> {
        let mut out = HashMap::new();
        if let Some(Value::Object(m)) = self.account_data("m.direct") {
            for (user, rooms) in m {
                for r in rooms.as_array().into_iter().flatten() {
                    if let Some(r) = r.as_str() {
                        out.insert(r.to_owned(), user.clone());
                    }
                }
            }
        }
        out
    }

    pub fn now(&self) -> u64 {
        js::now_ms()
    }
}
