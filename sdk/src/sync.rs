//! Sliding sync with one cursor per account. Local materialisation happens
//! before publishing the cursor. The store commits it with every changed
//! room, search row, retired send and account-data update.

use std::collections::{BTreeMap, BTreeSet};

use serde::Deserialize;
use serde_json::value::RawValue;
use serde_json::{Value, json};

use crate::client::{Client, RoomState};
use crate::error::{Error, Result};
use crate::model::{EvRecord, Event, Hero, Membership, Receipt, RoomRecord};
use crate::store::Batch;
use crate::{crypto, room};

pub const PATH: &str = "/_matrix/client/unstable/org.matrix.simplified_msc3575/sync";

/// Events the room list sorts by: what someone said, not who reacted.
pub const BUMP_TYPES: &[&str] = &[
    "m.room.message",
    "m.room.encrypted",
    "m.sticker",
    "m.call.invite",
    "m.poll.start",
    "m.room.create",
    "m.rtc.notification",
    "org.matrix.msc4075.rtc.notification",
];
/// Whether an event moves its room up the list: something said, not who reacted.
pub fn bumps(ev: &crate::model::Event) -> bool {
    BUMP_TYPES.contains(&ev.kind.as_str()) || ev.encrypted
}

fn required_state(full_members: bool) -> Value {
    let mut s = vec![
        json!(["m.room.create", ""]),
        json!(["m.room.name", ""]),
        json!(["m.room.avatar", ""]),
        json!(["m.room.topic", ""]),
        json!(["m.room.canonical_alias", ""]),
        json!(["m.room.encryption", ""]),
        json!(["m.room.join_rules", ""]),
        json!(["m.room.history_visibility", ""]),
        json!(["m.room.power_levels", ""]),
        json!(["m.room.pinned_events", ""]),
        json!(["m.room.tombstone", ""]),
        json!(["m.space.child", "*"]),
        json!(["m.space.parent", "*"]),
        json!(["org.matrix.msc3401.call.member", "*"]),
        json!(["m.call.member", "*"]),
        json!(["im.ponies.room_emotes", "*"]),
        json!(["m.bridge", "*"]),
        json!(["uk.half-shot.bridge", "*"]),
        json!(["m.room.member", "$ME"]),
        json!(["m.room.member", "$LAZY"]),
    ];
    if full_members {
        s.push(json!(["m.room.member", "*"]));
    }
    Value::Array(s)
}

fn request(c: &Client) -> Value {
    let pos = c.sync.borrow().clone();
    let count = pos.list_count.max(1);
    let mut subs = serde_json::Map::new();
    for id in c.subscribed.borrow().iter() {
        subs.insert(id.clone(), json!({ "timeline_limit": 30, "required_state": required_state(false), "include_heroes": true }));
    }
    json!({
        "conn_id": "chat",
        "lists": {
            "all": {
                "ranges": [[0, count.max(100) - 1]],
                "timeline_limit": 5,
                "required_state": required_state(false),
                "include_heroes": true,
                "bump_event_types": BUMP_TYPES,
            }
        },
        "room_subscriptions": subs,
        "extensions": {
            "to_device": { "enabled": true, "since": pos.to_device_since, "limit": 300 },
            "e2ee": { "enabled": true },
            "account_data": { "enabled": true, "lists": ["*"], "rooms": ["*"] },
            "receipts": { "enabled": true, "lists": ["*"], "rooms": ["*"] },
            "typing": { "enabled": true, "lists": ["*"], "rooms": ["*"] },
        }
    })
}

/// Each successful response advances one durable cursor. A wake interrupts
/// either the current request or a retry timer for this store alone.
#[derive(Default)]
struct Poller {
    failures: u32,
    probe: bool,
}

impl Poller {
    async fn step(&self, c: &Client) -> Result<()> {
        let path = {
            let state = c.sync.borrow();
            match state.pos.as_deref() {
                Some(p) => format!(
                    "{PATH}?pos={}&timeout={}",
                    crate::api::encode(p),
                    if self.probe { 0 } else { 30_000 }
                ),
                None => format!("{PATH}?timeout=0"),
            }
        };
        let payload = serde_json::to_vec(&request(c))?;
        let timeout = if self.probe { 10_000 } else { 45_000 };
        let response = c
            .api
            .send_abortable(
                "POST",
                &path,
                Some(&payload),
                Some("application/json"),
                timeout,
                c.runtime.key(),
            )
            .await?;
        if c.stopped.get() {
            return Err(Error::Cancelled);
        }
        apply(c, &response.body).await
    }

    fn retry(&mut self, e: &Error) -> u64 {
        let first = self.failures == 0;
        self.failures = self.failures.saturating_add(1);
        self.probe = true;
        if first && matches!(e,Error::Network(msg) if msg=="Timed out") {
            return 0;
        }
        let suggested = match e {
            Error::Server { retry_after_ms, .. } => retry_after_ms.unwrap_or_default(),
            _ => 0,
        };
        suggested.max(250 << self.failures.min(7)).min(30_000)
    }
}

pub async fn run(c: Client) {
    let mut poller = Poller::default();
    while !c.stopped.get() {
        if let Some(soft) = c.api.is_signed_out() {
            crate::session_ended(&c, soft);
            break;
        }
        let result = poller.step(&c).await;
        if c.stopped.get() {
            break;
        }
        match result {
            Ok(()) => {
                poller = Poller::default();
                c.set_status("running", false, None);
            }
            Err(Error::SignedOut { soft }) => {
                crate::session_ended(&c, soft);
                break;
            }
            Err(Error::Cancelled) => continue,
            Err(Error::Network(msg))
                if msg == "Cancelled" || msg.to_ascii_lowercase().contains("abort") =>
            {
                continue;
            }
            Err(e)
                if e.errcode() == Some("M_UNKNOWN_POS")
                    && c.sync.borrow_mut().pos.take().is_some() =>
            {
                c.set_status("running", true, None);
            }
            Err(e) => {
                if e.is_transient() {
                    c.set_status("offline", false, None)
                } else {
                    aza_rt::error!("sync stopped", why = aza_rt::kind(&e), status = e.status());
                    c.set_status("error", false, Some(e.to_string()))
                }
                let ms = poller.retry(&e);
                if ms > 0 {
                    c.runtime.pause(ms).await;
                }
            }
        }
    }
}

#[derive(Deserialize)]
struct Response<'a> {
    pos: String,
    #[serde(default)]
    lists: BTreeMap<String, ListResult>,
    #[serde(default, borrow)]
    rooms: BTreeMap<String, RoomResult<'a>>,
    #[serde(default, borrow)]
    extensions: Extensions<'a>,
}

#[derive(Deserialize)]
struct ListResult {
    #[serde(default)]
    count: u64,
}

#[derive(Deserialize, Default)]
struct RoomResult<'a> {
    #[serde(default)]
    name: Option<Value>,
    #[serde(default)]
    avatar: Option<Value>,
    #[serde(default)]
    heroes: Option<Vec<Hero>>,
    #[serde(default)]
    is_dm: Option<bool>,
    #[serde(default)]
    membership: Option<String>,
    #[serde(default, borrow)]
    invite_state: Option<Vec<&'a RawValue>>,
    #[serde(default, borrow)]
    stripped_state: Option<Vec<&'a RawValue>>,
    #[serde(default, borrow)]
    required_state: Vec<&'a RawValue>,
    #[serde(default, borrow)]
    timeline: Vec<&'a RawValue>,
    #[serde(default)]
    prev_batch: Option<String>,
    #[serde(default)]
    limited: bool,
    #[serde(default)]
    joined_count: Option<u64>,
    #[serde(default)]
    invited_count: Option<u64>,
    #[serde(default)]
    bump_stamp: Option<u64>,
    #[serde(default)]
    notification_count: Option<u64>,
    #[serde(default)]
    highlight_count: Option<u64>,
}

#[derive(Deserialize, Default)]
struct Extensions<'a> {
    #[serde(default, borrow)]
    to_device: Option<ToDevice<'a>>,
    #[serde(default)]
    e2ee: Option<E2ee>,
    #[serde(default, borrow)]
    account_data: Option<AccountData<'a>>,
    #[serde(default)]
    receipts: Option<RoomEvents>,
    #[serde(default)]
    typing: Option<RoomEvents>,
}

#[derive(Deserialize)]
struct ToDevice<'a> {
    next_batch: String,
    #[serde(default, borrow)]
    events: Vec<&'a RawValue>,
}

#[derive(Deserialize, Default)]
struct E2ee {
    #[serde(default)]
    device_lists: DeviceLists,
    #[serde(default)]
    device_one_time_keys_count: BTreeMap<String, u64>,
    #[serde(default)]
    device_unused_fallback_key_types: Option<Vec<String>>,
}

#[derive(Deserialize, Default)]
struct DeviceLists {
    #[serde(default)]
    changed: Vec<String>,
    #[serde(default)]
    left: Vec<String>,
}

#[derive(Deserialize, Default)]
struct AccountData<'a> {
    #[serde(default, borrow)]
    global: Vec<&'a RawValue>,
    #[serde(default, borrow)]
    rooms: BTreeMap<String, Vec<&'a RawValue>>,
}

#[derive(Deserialize, Default)]
struct RoomEvents {
    #[serde(default)]
    rooms: BTreeMap<String, Value>,
}

/// One response owns changes up to and including the cursor commit. Retain a
/// read lease until the last receipt has been evaluated against that timeline.
#[derive(Default)]
struct Frame {
    changed: BTreeSet<String>,
    track: BTreeSet<String>,
    leases: Vec<std::rc::Rc<crate::directory::Window>>,
    account: bool,
}

#[derive(Deserialize)]
struct Data {
    #[serde(rename = "type")]
    kind: String,
    #[serde(default)]
    content: Value,
}

impl Frame {
    fn account_data(&mut self, c: &Client, data: &AccountData<'_>) {
        let mut all = false;
        let mut map = c.account.borrow_mut();
        for value in &data.global {
            let Ok(Data { kind, content }) = serde_json::from_str(value.get()) else {
                continue;
            };
            self.account = true;
            if map.get(&kind) == Some(&content) {
                continue;
            }
            all |= matches!(
                kind.as_str(),
                "m.direct" | "m.ignored_user_list" | "m.push_rules"
            );
            map.insert(kind, content);
        }
        drop(map);
        if all {
            c.account_changed();
            self.changed.extend(c.rooms.borrow().keys().cloned());
        }
        for (id, events) in &data.rooms {
            c.with_room_mut(id, |r| {
                for raw in events {
                    let Ok(Data { kind, content }) = serde_json::from_str(raw.get()) else {
                        continue;
                    };
                    if r.rec.account_data.get(&kind) != Some(&content) {
                        r.rec.account_data.insert(kind, content);
                        r.dirty = true;
                        self.changed.insert(id.clone());
                    }
                }
            });
        }
    }

    async fn receipts(&mut self, c: &Client, events: RoomEvents) -> Result<()> {
        for (id, ev) in events.rooms {
            let mine = ev["content"].as_object().is_some_and(|by_event| {
                by_event.values().any(|v| {
                    ["m.read", "m.read.private"]
                        .iter()
                        .any(|k| v[*k].get(&c.me).is_some())
                })
            });
            if mine && c.room_exists(&id) {
                self.leases.push(c.ensure_loaded(&id).await?);
            }
            if apply_receipts(c, &id, &ev) || mine {
                self.changed.insert(id);
            }
        }
        Ok(())
    }

    fn typing(&mut self, c: &Client, events: RoomEvents) -> Result<()> {
        for (id, ev) in events.rooms {
            let users: Vec<_> = ev["content"]["user_ids"]
                .as_array()
                .into_iter()
                .flatten()
                .filter_map(Value::as_str)
                .filter(|u| *u != c.me)
                .map(str::to_owned)
                .collect();
            let changed = c.with_room_mut(&id, |r| {
                if r.typing == users {
                    return false;
                }
                r.typing.clone_from(&users);
                true
            });
            if changed == Some(true) {
                crate::ops::topics::typing(c, &id);
                // The chat list says it too.
                self.changed.insert(id);
            }
        }
        Ok(())
    }

    async fn publish(
        mut self,
        c: &Client,
        next: crate::client::SyncPos,
        empty: bool,
    ) -> Result<()> {
        let ready = empty || c.rooms.borrow().len() as u64 >= next.list_count;
        let loaded = ready && !c.list_loaded.replace(true);
        if loaded || c.sync.borrow().pos.is_none() {
            self.changed.extend(c.rooms.borrow().keys().cloned());
        }
        // Materialise first, so the durable room preview and unread count are
        // from the same event as the cursor. Replay after an I/O error is
        // idempotent. Only the successful write can advance the long poll.
        if loaded && self.changed.is_empty() {
            room::refresh_list(c, &self.changed);
        } else {
            c.refresh(&self.changed);
        }
        let mut batch = Batch::default();
        batch.meta("sync", &next)?;
        if self.account {
            batch.meta("account", &*c.account.borrow())?;
        }
        let queue_revision = c.sends.borrow().claimed;
        if queue_revision != 0 {
            crate::timeline::send::write_queue(c, &mut batch)?;
        }
        c.persist(batch, false).await?;
        if c.sends.borrow().claimed == queue_revision {
            c.sends.borrow_mut().claimed = 0;
        }
        let first = c.sync.replace(next).pos.is_none();
        if first || self.account {
            c.emit_settings();
            crate::presence::follow(c);
        }
        c.runtime.signal("crypto-ready");
        crate::history::notify(c, &self.changed);
        self.leases.clear();
        for room in self.track {
            crypto::track_members(c, &room).await;
        }
        Ok(())
    }
}

pub(crate) async fn apply(c: &Client, body: &[u8]) -> Result<()> {
    let Response {
        pos,
        lists,
        rooms,
        extensions,
    } = serde_json::from_slice(body)?;
    let Extensions {
        to_device,
        e2ee,
        account_data,
        typing,
        receipts,
    } = extensions;
    let mut next = c.sync.borrow().clone();
    next.pos = Some(pos);
    if let Some(list) = lists.get("all") {
        next.list_count = list.count;
    }
    if e2ee
        .as_ref()
        .is_some_and(|v| !v.device_lists.changed.is_empty() || !v.device_lists.left.is_empty())
        || account_data.as_ref().is_some_and(|v| !v.global.is_empty())
    {
        c.runtime.keys_changed();
    }
    let since = to_device.as_ref().map(|d| d.next_batch.clone());
    if since.is_some() {
        next.to_device_since = since.clone();
    }
    let (device, keys) = crypto::receive_sync(
        c,
        to_device.as_ref().map_or(&[], |d| d.events.as_slice()),
        e2ee.as_ref()
            .map(|e| (&e.device_lists.changed, &e.device_lists.left)),
        e2ee.as_ref().map(|e| &e.device_one_time_keys_count),
        e2ee.as_ref()
            .and_then(|e| e.device_unused_fallback_key_types.as_ref()),
        since,
    )
    .await?;
    let mut frame = Frame::default();
    let empty = rooms.is_empty();
    let mut slice = crate::rt::monotonic();
    for (id, change) in rooms {
        frame.room(c, id, change).await?;
        // The wasm executor also services input, sends and visible room opens.
        if cfg!(target_arch = "wasm32") && crate::rt::monotonic() - slice > 6.0 {
            crate::rt::sleep(0).await;
            slice = crate::rt::monotonic();
        }
    }
    if let Some(data) = account_data {
        frame.account_data(c, &data);
    }
    if let Some(events) = receipts {
        frame.receipts(c, events).await?;
    }
    if let Some(events) = typing {
        frame.typing(c, events)?;
    }
    frame.publish(c, next, empty).await?;
    crypto::after_sync(c, device, keys).await;
    crypto::pump(c);
    Ok(())
}

#[derive(Deserialize)]
struct StateKey<'a> {
    #[serde(rename = "type", borrow)]
    kind: std::borrow::Cow<'a, str>,
    #[serde(borrow)]
    state_key: std::borrow::Cow<'a, str>,
}

impl RoomResult<'_> {
    fn update_header(&mut self, r: &mut RoomRecord) {
        if let Some(m) = &self.membership {
            r.membership = Membership::from_str(m);
        } else if self.invite_state.is_some() || self.stripped_state.is_some() {
            r.membership = Membership::Invited;
        }
        if let Some(v) = self.name.take() {
            r.server_name = v.as_str().map(str::to_owned);
        }
        if let Some(v) = self.avatar.take() {
            r.server_avatar = v.as_str().map(str::to_owned);
        }
        if let Some(heroes) = self.heroes.take() {
            r.heroes = heroes;
        }
        r.is_dm = self.is_dm.unwrap_or(r.is_dm);
        r.joined_count = self.joined_count.unwrap_or(r.joined_count);
        r.invited_count = self.invited_count.unwrap_or(r.invited_count);
        r.bump_stamp = r.bump_stamp.max(self.bump_stamp.unwrap_or_default());
        r.notification_count = self.notification_count.unwrap_or(r.notification_count);
        r.highlight_count = self.highlight_count.unwrap_or(r.highlight_count);
        if let Some(stripped) = self
            .invite_state
            .take()
            .or_else(|| self.stripped_state.take())
        {
            r.stripped = stripped.into_iter().map(|s| s.get().to_owned()).collect();
            r.state_ver += 1;
        }
        for raw in &self.required_state {
            if let Ok(StateKey { kind, state_key }) = serde_json::from_str(raw.get()) {
                r.set_state(&kind, &state_key, raw.get().to_owned());
            }
        }
    }
}

fn redaction_target(event: &Event) -> Option<String> {
    if event.kind != "m.room.redaction" {
        return None;
    }
    if let Some(target) = event
        .content
        .get("redacts")
        .or_else(|| event.unsigned.get("redacts"))
        .and_then(Value::as_str)
    {
        return Some(target.to_owned());
    }
    #[derive(Deserialize)]
    struct Redaction {
        redacts: String,
    }
    serde_json::from_str::<Redaction>(&event.rec.raw)
        .ok()
        .map(|v| v.redacts)
}

impl Frame {
    async fn room(&mut self, c: &Client, id: String, mut change: RoomResult<'_>) -> Result<()> {
        use crate::timeline::{chunks, paginate, send};
        use std::rc::Rc;

        if !c.room_exists(&id) {
            c.rooms.borrow_mut().insert(
                id.clone(),
                RoomState::new(RoomRecord {
                    id: id.clone(),
                    ..Default::default()
                }),
            );
        }
        let mut input = Vec::with_capacity(change.timeline.len());
        let mut ids = Vec::with_capacity(change.timeline.len());
        if !change.timeline.is_empty() {
            self.leases.push(c.ensure_loaded(&id).await?);
            for value in std::mem::take(&mut change.timeline) {
                let raw = value.get();
                let Some(eid) = event_id_of(raw) else {
                    continue;
                };
                let hidden = c.sends.borrow().taken_back.contains(&eid);
                let mut row = EvRecord {
                    seq: 0,
                    raw: raw.to_owned(),
                    txn: None,
                    clear: None,
                    shield: None,
                    utd: None,
                    redacted_by: hidden.then(|| "local".into()),
                };
                if !hidden {
                    crypto::decrypt_record(c, &id, &mut row).await;
                }
                input.push(row);
                ids.push(Some(eid));
            }
        }
        let existing = if !input.is_empty()
            && c.with_room(&id, |r| !r.rec.chunks.is_empty())
                .unwrap_or(false)
        {
            paginate::positions(c, &id, &ids).await?
        } else {
            Default::default()
        };
        let mut redactions = Vec::new();
        let mut skipped = false;
        let mut notifications = Vec::new();
        let watched = c.watched.borrow().contains(&id);
        {
            let mut rooms = c.rooms.borrow_mut();
            let Some(r) = rooms.get_mut(&id) else {
                return Ok(());
            };
            let members = r.rec.state_gen;
            change.update_header(&mut r.rec);
            r.dirty = true;
            if !input.is_empty() {
                let runs = r.rec.chunks.len();
                let (mut earlier, live) = chunks::apply_sync(
                    &mut r.rec,
                    input,
                    &ids,
                    change.limited,
                    change.prev_batch.as_deref(),
                    &existing,
                );
                skipped = runs > 0 && r.rec.chunks.len() > runs;
                send::claim(c, &id, &mut earlier);
                for e in r.place(earlier) {
                    if bumps(&e) {
                        r.rec.activity = r.rec.activity.max(e.ts);
                    }
                }
                // Decode the body once and share that instance with display,
                // full-text indexing, ordering and the pending write journal.
                let mut parsed: Vec<_> = live.into_iter().filter_map(Event::parse).collect();
                for ev in &mut parsed {
                    if let Some(key) = &ev.state_key
                        && !ev.redacted
                    {
                        r.rec.set_state(&ev.kind, key, ev.rec.raw.clone());
                    }
                    if let Some(target) = redaction_target(ev) {
                        c.sends.borrow_mut().taken_back.remove(&target);
                        redactions.push((target, ev.event_id.clone()));
                    }
                    if bumps(ev) {
                        r.rec.activity = r.rec.activity.max(ev.ts);
                    }
                    if ev.sender == c.me {
                        ev.rec.txn = ev.unsigned["transaction_id"].as_str().map(str::to_owned);
                    }
                    if watched {
                        notifications.push(crate::ops::widget_json(&id, ev));
                    }
                }
                send::claim_live(c, &id, &mut parsed);
                r.stage(parsed.into_iter().map(Rc::new).collect());
            }
            if members != r.rec.state_gen && r.rec.is_encrypted() {
                self.track.insert(id.clone());
            }
        }
        if skipped {
            crate::pages::skipped(c, &id);
        }
        for (target, by) in redactions {
            apply_redaction(c, &id, &target, &by);
        }
        for payload in notifications {
            c.feeds.event(format!("roomEvent:{id}"), payload.to_string());
        }
        self.changed.insert(id);
        Ok(())
    }
}

pub fn event_id_of(raw: &str) -> Option<String> {
    #[derive(Deserialize)]
    struct Id {
        event_id: Option<String>,
    }
    serde_json::from_str::<Id>(raw).ok()?.event_id
}

/// Redacts a stored event (from a redaction that arrived later).
pub fn apply_redaction(c: &Client, room: &str, target: &str, by: &str) {
    c.with_room_mut(room, |r| {
        let Some(ev) = r.find(target).cloned() else {
            return;
        };
        if ev.redacted {
            return;
        }
        let mut rec = ev.rec.clone();
        rec.redacted_by = Some(by.to_owned());
        rec.clear = None;
        r.replace(rec);
    });
}

fn apply_receipts(c: &Client, id: &str, ev: &Value) -> bool {
    let Some(content) = ev.get("content").and_then(Value::as_object) else {
        return false;
    };
    let mut rooms = c.rooms.borrow_mut();
    let Some(room) = rooms.get_mut(id) else {
        return false;
    };
    let pos: std::collections::HashMap<&str, i64> = room
        .events
        .as_deref()
        .unwrap_or_default()
        .iter()
        .map(|e| (e.event_id.as_str(), e.rec.seq))
        .collect();
    let mut changed = false;
    for (event_id, types) in content {
        for kind in ["m.read", "m.read.private"] {
            let Some(users) = types.get(kind).and_then(Value::as_object) else {
                continue;
            };
            if kind == "m.read.private" && !users.contains_key(&c.me) {
                continue;
            }
            for (user, r) in users {
                let thread = r
                    .get("thread_id")
                    .and_then(Value::as_str)
                    .map(str::to_owned);
                // Only the main timeline's (or unthreaded) receipts place someone in a chat.
                if thread.as_deref().is_some_and(|t| t != "main") {
                    continue;
                }
                let ts = r.get("ts").and_then(Value::as_u64).unwrap_or(0);
                let newer = match room.rec.receipts.get(user) {
                    None => true,
                    Some(old) => match (pos.get(event_id.as_str()), pos.get(old.event_id.as_str()))
                    {
                        (Some(a), Some(b)) => a > b,
                        (Some(_), None) => true,
                        (None, Some(_)) => false,
                        (None, None) => ts >= old.ts,
                    },
                };
                if newer && room.rec.receipts.get(user).map(|o| &o.event_id) != Some(event_id) {
                    room.rec.receipts.insert(
                        user.clone(),
                        Receipt {
                            event_id: event_id.clone(),
                            ts,
                            thread,
                        },
                    );
                    changed = true;
                }
            }
        }
    }
    if changed {
        room.dirty = true;
    }
    changed
}

/// The keys sent to this device since sync last ran, without the rest of sync: for the iPhone's
/// notification extension, opening a message the app (stopped in the background) hasn't the key
/// to yet. Its own connection, so the app's position stays the app's; the to-device position
/// moves for both, as the server drops what it has delivered.
pub async fn catch_up_keys(c: &Client) -> Result<()> {
    let stored: Option<crate::client::SyncPos> = c.store.meta("sync").await?;
    let since = stored
        .as_ref()
        .and_then(|p| p.to_device_since.clone())
        .or_else(|| c.sync.borrow().to_device_since.clone());
    let body = json!({
        "conn_id": "notifications",
        "lists": {},
        "extensions": {
            "to_device": { "enabled": true, "since": since, "limit": 300 },
            "e2ee": { "enabled": true },
        }
    });
    let bytes = serde_json::to_vec(&body)?;
    let res = c
        .api
        .send(
            "POST",
            &format!("{PATH}?timeout=0"),
            Some(&bytes),
            Some("application/json"),
            10_000,
        )
        .await?;
    if !(200..300).contains(&res.status) {
        return Err(crate::api::server_error(res.status, &res.body, None));
    }
    let r: Response = serde_json::from_slice(&res.body)?;
    let next = r
        .extensions
        .to_device
        .as_ref()
        .map(|t| t.next_batch.clone());
    crypto::receive_sync(
        c,
        r.extensions
            .to_device
            .as_ref()
            .map(|t| t.events.as_slice())
            .unwrap_or(&[]),
        r.extensions
            .e2ee
            .as_ref()
            .map(|e| (&e.device_lists.changed, &e.device_lists.left)),
        r.extensions
            .e2ee
            .as_ref()
            .map(|e| &e.device_one_time_keys_count),
        r.extensions
            .e2ee
            .as_ref()
            .and_then(|e| e.device_unused_fallback_key_types.as_ref()),
        next.clone(),
    )
    .await?;
    if let Some(n) = next {
        let mut pos = stored.unwrap_or_default();
        pos.to_device_since = Some(n.clone());
        c.sync.borrow_mut().to_device_since = Some(n);
        let mut b = Batch::default();
        b.meta("sync", &pos)?;
        c.store.commit(b, true).await?;
    }
    Ok(())
}
