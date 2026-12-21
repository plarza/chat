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
use crate::store::Store;
use crate::{rt, room, timeline, timeline::diff};

/// How many of a room's newest events stay in memory while it isn't open: enough for its
/// preview and unread count. The rest stay stored, and load as an open room scrolls back.
pub const TAIL: usize = 100;

/// A room in memory: its record, and its newest events once they're needed.
pub struct RoomState {
    pub rec: RoomRecord,
    /// Changes when an existing position may no longer refer to the same event.
    pub revision: u64,
    /// Every stored event from `floor` on, in the timeline's order (`None` until loaded).
    pub events: Option<Vec<Ev>>,
    /// Where what's in memory starts: older events stay stored, and load as an open room scrolls
    /// back. `i64::MIN` when all of them are in memory.
    pub floor: i64,
    pub typing: Vec<String>,
    /// Its record changed since it was last stored.
    pub dirty: bool,
    /// Events to store with the next commit.
    pub unsaved: Vec<Ev>,
    pub(super) write_revision: u64,
    pub(super) lease: std::rc::Weak<crate::directory::Window>,
    pub(super) park_after_write: bool,
}

/// Match SQLite's last-write-wins order when one sync contains a replacement.
/// Vec::dedup_by passes the element it would discard first.
fn keep_latest(next: &mut Ev, kept: &mut Ev) -> bool {
    if next.rec.seq != kept.rec.seq { return false }
    std::mem::swap(next, kept);
    true
}

impl RoomState {
    pub fn new(rec: RoomRecord) -> Self {
        RoomState { rec, revision: 0, events: None, floor: i64::MAX, typing: vec![], dirty: false, unsaved: vec![], write_revision: 0, lease: Default::default(), park_after_write: false }
    }
    pub fn events(&self) -> &[Ev] {
        self.events.as_deref().unwrap_or(&[])
    }
    /// Events placed that the store may not have yet: being written, then waiting to be, the
    /// newer version of one last.
    pub fn pending(&self) -> impl Iterator<Item = &Ev> {
        self.unsaved.iter()
    }
    pub fn find(&self, event_id: &str) -> Option<&Ev> {
        self.events().iter().rev().find(|e| e.event_id == event_id)
    }
    /// Replaces an event (same seq) with a new version of its record.
    pub fn replace(&mut self, rec: EvRecord) -> Option<Ev> {
        let events = self.events.as_mut()?;
        let i = events.binary_search_by_key(&rec.seq, |e| e.rec.seq).ok()?;
        let ev = Rc::new(Event::parse(rec)?);
        self.revision += 1;
        events[i] = ev.clone();
        self.unsaved.push(ev.clone());
        Some(ev)
    }

    /// Share the parsed events between the view, pending writes and the search
    /// index. A backwards page is one splice, even thousands of rows into a room.
    pub fn place(&mut self, recs: Vec<EvRecord>) -> Vec<Ev> {
        let placed: Vec<_> = recs.into_iter().filter_map(Event::parse).map(Rc::new).collect();
        self.stage(placed)
    }

    pub fn stage(&mut self, placed: Vec<Ev>) -> Vec<Ev> {
        if placed.is_empty() { return placed }
        if let Some(events) = self.events.as_mut() {
            let mut page: Vec<_> = placed.iter().filter(|e| e.rec.seq >= self.floor).cloned().collect();
            page.sort_by_key(|e| e.rec.seq);
            page.dedup_by(keep_latest);
            if let Some(first) = page.first() {
                let at = events.partition_point(|e| e.rec.seq < first.rec.seq);
                if at == events.len() {
                    events.append(&mut page);
                } else {
                    self.revision += 1;
                    if page.last().unwrap().rec.seq < events[at].rec.seq {
                        events.splice(at..at, page);
                    } else {
                        // One sync can fill several distinct holes.
                        events.extend(page);
                        events[at..].sort_by_key(|e| e.rec.seq);
                        events.dedup_by(keep_latest);
                    }
                }
            }
        }
        self.unsaved.extend(placed.iter().cloned());
        self.dirty = true;
        placed
    }
    /// Lets go of all but the newest `keep` events in memory.
    pub fn trim(&mut self, keep: usize) {
        if let Some(events) = self.events.as_mut()
            && events.len() > keep
        {
            self.revision += 1;
            events.drain(..events.len() - keep);
            events.shrink_to_fit();
            self.floor = events.first().map_or(i64::MAX, |e| e.rec.seq);
        }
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

/// A view owns the history it opened. Only the main room and threads show live sends.
pub enum ViewKind {
    Opening,
    Room,
    Thread(String),
    Pinned(Vec<Ev>),
    Around(timeline::paginate::Context),
}

/// An open timeline and the items it last showed.
pub struct View {
    /// Each opening is distinct, even a quick close and reopen of the same search result.
    pub subscription: u64,
    pub room: String,
    pub kind: ViewKind,
    pub items: Vec<diff::Item>,
    /// Which `items` these are: a diff goes from one version to the next, and the UI applies
    /// one only to the version it was made from (`timeline::refresh`).
    pub version: u64,
    pub pagination: &'static str,
    /// How many of the room's newest timeline events it shows (grows as it paginates).
    pub window: usize,
    pub projection: timeline::Projection,
}

impl View {
    pub fn at_start(&self) -> bool {
        self.items.first().is_some_and(|item| item.id == "start")
    }
}

/// What the room list works out from global account data, for every room alike.
pub struct Derived {
    /// Different for each working-out: what was worked out from older rules is stale.
    pub generation: u64,
    pub rules: ruma::push::Ruleset,
    pub ignored: BTreeSet<String>,
    /// DM rooms, and with whom.
    pub direct: HashMap<String, String>,
}

impl Derived {
    fn of(account: &BTreeMap<String, Value>, me: &str) -> Derived {
        let rules = account
            .get("m.push_rules")
            .and_then(|v| ruma::push::Ruleset::deserialize(&v["global"]).ok())
            .or_else(|| ruma::OwnedUserId::try_from(me).ok().map(|m| ruma::push::Ruleset::server_default(&m)))
            .unwrap_or_default();
        let ignored = account
            .get("m.ignored_user_list")
            .and_then(|v| v.get("ignored_users").and_then(Value::as_object).map(|o| o.keys().cloned().collect()))
            .unwrap_or_default();
        let mut direct = HashMap::new();
        if let Some(Value::Object(m)) = account.get("m.direct") {
            for (user, rooms) in m {
                for r in rooms.as_array().into_iter().flatten().filter_map(Value::as_str) {
                    direct.insert(r.to_owned(), user.clone());
                }
            }
        }
        static GENERATION: std::sync::atomic::AtomicU64 = std::sync::atomic::AtomicU64::new(0);
        let generation = GENERATION.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
        Derived { generation, rules, ignored, direct }
    }
}

pub struct Inner {
    pub runtime: Rc<crate::runtime::Runtime>,
    pub api: Rc<Api>,
    pub store: Store,
    pub olm: OlmMachine,
    pub me: String,
    pub device: String,
    pub rooms: RefCell<crate::directory::Directory>,
    /// Global account data, by type.
    pub account: RefCell<BTreeMap<String, Value>>,
    pub settings: RefCell<String>,
    pub account_writes: RefCell<BTreeMap<String, std::rc::Weak<async_lock::Mutex<()>>>>,
    /// Worked out from `account` (see `derived`); `None` once it changes.
    pub derived: RefCell<Option<Rc<Derived>>>,
    pub sync: RefCell<SyncPos>,
    pub status: RefCell<Status>,
    pub emitter: rt::Emitter,
    pub views: RefCell<BTreeMap<String, View>>,
    /// The ordered room ids as last shown. Each room holds its last summary.
    pub list: RefCell<room::Index>,
    pub list_loaded: Cell<bool>,
    pub stopped: Cell<bool>,
    /// Rooms the UI has open: subscribed with a bigger timeline.
    pub subscribed: RefCell<BTreeSet<String>>,
    pub crypto_busy: Cell<bool>,
    pub crypto_again: Cell<bool>,
    /// Sends waiting or failed, per room: their local echoes.
    pub media: crate::media::Cache,
    pub sends: RefCell<crate::timeline::send::Queue>,
    pub profile: RefCell<(Option<String>, Option<String>)>,
    /// Events fetched outside the timelines (quotes, thread roots, pins); `None`: not there.
    pub fetched: RefCell<HashMap<String, Option<Ev>>>,
    pub fetching: RefCell<BTreeSet<String>>,
    /// Threads' replies fetched from the server, by root.
    pub threads: RefCell<HashMap<String, crate::timeline::paginate::ThreadPages>>,
    /// One encryption at a time: room keys are shared in order.
    pub encrypting: async_lock::Mutex<()>,
    pub verification: RefCell<crate::crypto::verify::Current>,
    pub qr: RefCell<Option<Vec<u8>>>,
    pub spaces_json: RefCell<Option<String>>,
    pub crypto_state: RefCell<String>,
    /// Reading every chat's history in (`history`).
    pub history: RefCell<crate::history::State>,
    pub recovery: RefCell<crate::crypto::recovery::State>,
    /// Rooms a call widget watches: their new events are passed on as they come.
    pub watched: RefCell<BTreeSet<String>>,
}

pub type Client = Rc<Inner>;

impl Inner {
    /// Sends `payload` (JSON text) on `topic`. `kind`: "snapshot" replaces what late subscribers
    /// get; "delta" goes to subscribers only; "event" is neither kept nor applied.
    pub fn emit(&self, topic: &str, kind: &str, payload: &str) {
        (self.emitter)(topic, kind, payload);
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

    pub fn subscription(&self, key: &str) -> Option<u64> {
        self.views.borrow().get(key).map(|v| v.subscription)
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

    /// Shows the UI what changed in these rooms: the room list and their open timelines.
    pub fn refresh(self: &Rc<Self>, changed: &BTreeSet<String>) {
        if changed.is_empty() {
            return;
        }
        for id in changed { self.runtime.signal(id); }
        room::refresh_list(self, changed);
        let keys: Vec<String> = self.views.borrow().iter().filter(|(_, v)| !matches!(v.kind, ViewKind::Opening) && changed.contains(&v.room)).map(|(k, _)| k.clone()).collect();
        for k in keys {
            timeline::refresh(self, &k);
        }
    }

    pub fn account_data(&self, kind: &str) -> Option<Value> {
        self.account.borrow().get(kind).cloned()
    }

    /// Only publish the settings consumed by the clients. Other account
    /// records, including secret storage, stay inside the engine.
    pub fn emit_settings(&self) {
        if self.sync.borrow().pos.is_none() {
            return;
        }
        let snapshot = {
            let data = self.account.borrow();
            let field = |key: &str| data.get(key).unwrap_or(&Value::Null);
            let strings = |value: &Value| {
                value.as_array().into_iter().flatten().filter_map(Value::as_str)
                    .filter(|s| !s.is_empty()).map(str::to_owned).collect::<Vec<_>>()
            };
            let privacy = field("network.aza.chat.privacy");
            let ignored = field("m.ignored_user_list")["ignored_users"].as_object()
                .into_iter().flat_map(|m| m.keys()).collect::<Vec<_>>();
            json!({
                "reactions": strings(&field("network.aza.chat.reactions")["reactions"]),
                "spaceOrder": strings(&field("network.aza.chat.space_order")["order"]),
                "ignored": ignored,
                "privacy": {
                    "readReceipts": privacy["readReceipts"] != false,
                    "typing": privacy["typing"] != false,
                    "presence": privacy["presence"] != false
                }
            }).to_string()
        };
        if *self.settings.borrow() == snapshot { return; }
        self.settings.replace(snapshot.clone());
        self.emit("settings", "snapshot", &snapshot);
    }

    pub async fn put_account_data(&self, kind: &str, content: Value) -> Result<()> {
        self.edit_account_data(kind, |_| content).await
    }

    /// Serialize changes to the same Matrix record across tabs. Edits to
    /// lists must see the preceding successful value, including after a rollback.
    pub async fn edit_account_data(&self, kind: &str, edit: impl FnOnce(Option<&Value>) -> Value) -> Result<()> {
        let lock = {
            let mut writes = self.account_writes.borrow_mut();
            writes.retain(|_, lock| lock.strong_count() != 0);
            let slot = writes.entry(kind.to_owned()).or_default();
            slot.upgrade().unwrap_or_else(|| {
                let lock = Rc::new(async_lock::Mutex::new(()));
                *slot = Rc::downgrade(&lock);
                lock
            })
        };
        let _guard = lock.lock().await;
        // Notification extensions open a usable store without a sync loop.
        // Only closing that store invalidates a queued account data edit.
        if self.runtime.is_closed() { return Err(Error::Cancelled); }
        let content = edit(self.account.borrow().get(kind));
        let was = self.account.borrow_mut().insert(kind.to_owned(), content.clone());
        self.account_changed();
        self.emit_settings();
        let path = format!("/_matrix/client/v3/user/{}/account_data/{}", crate::api::encode(&self.me), crate::api::encode(kind));
        if let Err(e) = self.api.put(&path, &content).await {
            if self.account.borrow().get(kind) != Some(&content) { return Err(e) }
            match was {
                Some(v) => self.account.borrow_mut().insert(kind.to_owned(), v),
                None => self.account.borrow_mut().remove(kind),
            };
            self.account_changed();
            self.emit_settings();
            return Err(e);
        }
        Ok(())
    }

    /// Sets one type of global account data here (as sync or the server told).
    pub fn set_account_data(&self, kind: &str, content: Value) {
        self.account.borrow_mut().insert(kind.to_owned(), content);
        self.account_changed();
    }

    /// Account data changed underneath: what's worked out from it is worked out again.
    pub fn account_changed(&self) {
        self.derived.borrow_mut().take();
    }

    /// The push rules, who you ignore and your DMs, worked out once per change.
    pub fn derived(&self) -> Rc<Derived> {
        if let Some(d) = self.derived.borrow().as_ref() {
            return d.clone();
        }
        let d = Rc::new(Derived::of(&self.account.borrow(), &self.me));
        *self.derived.borrow_mut() = Some(d.clone());
        d
    }


    pub fn now(&self) -> u64 {
        rt::now_ms()
    }
}
