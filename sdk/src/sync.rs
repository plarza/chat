//! Simplified sliding sync (MSC4186): one long-poll at a time, each response applied whole.
//!
//! A response is applied in this order: to-device and key changes into the crypto machine
//! (which commits them itself), then rooms, account data, receipts and typing, then the store
//! (the rooms, their new events and the new position in one transaction), then the UI. A crash
//! between the two commits only means the server sends the same batch again.

use std::collections::{BTreeMap, BTreeSet};
use std::rc::Rc;

use serde::Deserialize;
use serde_json::value::RawValue;
use serde_json::{Value, json};

use crate::client::{Client, RoomState};
use crate::error::{Error, Result};
use crate::rt;
use crate::model::{EvRecord, Event, Hero, Membership, Receipt, RoomRecord};
use crate::store::Batch;
use crate::{crypto, room};

pub const PATH: &str = "/_matrix/client/unstable/org.matrix.simplified_msc3575/sync";
const ABORT_KEY: &str = "sync";
/// Events the room list sorts by: what someone said, not who reacted.
pub const BUMP_TYPES: &[&str] = &["m.room.message", "m.room.encrypted", "m.sticker", "m.call.invite", "m.poll.start", "m.room.create", "m.rtc.notification", "org.matrix.msc4075.rtc.notification"];
/// Whether an event moves its room up the list: something said, not who reacted.
pub fn bumps(ev: &crate::model::Event) -> bool {
    BUMP_TYPES.contains(&ev.kind.as_str()) || ev.encrypted
}

/// Events a stored timeline starts a new run after, when the response skipped some.
pub const GAP: i64 = 1 << 24;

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

/// Wakes the long-poll now, so the next request carries a change (a room opened).
pub fn wake() {
    rt::abort(ABORT_KEY);
}

/// Connections that went silent under a request (the machine slept mid long-poll) stay in the
/// browser's pool looking alive, and each request after takes one and waits on it until it times
/// out. A few quick requests at once take them all and time out together, so what follows gets a
/// fresh connection.
fn drain_pool(hs: &str) {
    for _ in 0..6 {
        let url = format!("{hs}/_matrix/client/versions");
        rt::spawn(async move {
            let _ = rt::http("GET", &url, &[], None, 4_000).await;
        });
    }
}

pub async fn run(c: Client) {
    let mut failures: u32 = 0;
    // After a request that never answered: quick polls, until one does.
    let mut recovering = false;
    loop {
        if c.stopped.get() || c.api.is_signed_out() {
            break;
        }
        let first = c.sync.borrow().pos.is_none();
        let body = request(&c);
        let path = match &c.sync.borrow().pos {
            Some(p) if !recovering => format!("{PATH}?pos={}&timeout=30000", crate::api::encode(p)),
            Some(p) => format!("{PATH}?pos={}&timeout=0", crate::api::encode(p)),
            None => format!("{PATH}?timeout=0"),
        };
        if failures == 0 {
            c.set_status("running", first, None);
        }
        let bytes = serde_json::to_vec(&body).unwrap_or_default();
        let res = c.api.send_abortable("POST", &path, Some(&bytes), Some("application/json"), if recovering { 10_000 } else { 45_000 }, ABORT_KEY).await;
        if c.stopped.get() {
            break;
        }
        match res {
            Ok(res) => match apply(&c, &res.body).await {
                Ok(()) => {
                    failures = 0;
                    recovering = false;
                    c.set_status("running", false, None);
                }
                Err(e) => {
                    failures += 1;
                    rt::error(&format!("[sync] couldn't apply a response: {e}"));
                    c.set_status("error", false, Some(e.to_string()));
                    rt::sleep(backoff(failures)).await;
                }
            },
            Err(Error::SignedOut { soft }) => {
                crate::session_ended(&c, soft);
                break;
            }
            Err(Error::Server { errcode, .. }) if errcode == "M_UNKNOWN_POS" => {
                // The server forgot this connection: start it again (what's stored stays).
                c.sync.borrow_mut().pos = None;
            }
            Err(e) => {
                // Aborted on purpose (a room opened): go again at once.
                if let Error::Network(m) = &e
                    && (m.contains("abort") || m == "Cancelled")
                {
                    continue;
                }
                failures += 1;
                if matches!(&e, Error::Network(m) if m == "Timed out") {
                    if !recovering {
                        drain_pool(&c.api.hs);
                    }
                    recovering = true;
                    // Straight on: the wait was the timeout.
                    c.set_status("offline", false, None);
                    continue;
                }
                let offline = e.is_transient();
                c.set_status(if offline { "offline" } else { "error" }, false, if offline { None } else { Some(e.to_string()) });
                rt::sleep(backoff(failures)).await;
            }
        }
    }
}

fn backoff(failures: u32) -> u64 {
    (500u64 << failures.min(6)).min(30_000)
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

/// What a response did, for what follows it.
#[derive(Default)]
pub struct Applied {
    pub changed: BTreeSet<String>,
    /// Rooms whose members changed, in encrypted rooms: their devices must be tracked.
    pub track: BTreeSet<String>,
}

/// Only an event's type, to tell what changed without reading the rest.
#[derive(Deserialize)]
struct TypeOnly {
    #[serde(rename = "type")]
    kind: String,
}

async fn apply(c: &Client, body: &[u8]) -> Result<()> {
    let res: Response = serde_json::from_slice(body)?;
    let mut applied = Applied::default();
    let first_batch = c.sync.borrow().pos.is_none();

    // 1. The crypto machine: to-device messages, device lists, key counts.
    let to_device_since = res.extensions.to_device.as_ref().map(|t| t.next_batch.clone());
    let (to_device, keys) = crypto::receive_sync(
        c,
        res.extensions.to_device.as_ref().map(|t| t.events.as_slice()).unwrap_or(&[]),
        res.extensions.e2ee.as_ref().map(|e| (&e.device_lists.changed, &e.device_lists.left)),
        res.extensions.e2ee.as_ref().map(|e| &e.device_one_time_keys_count),
        res.extensions.e2ee.as_ref().and_then(|e| e.device_unused_fallback_key_types.as_ref()),
        to_device_since.clone(),
    )
    .await?;

    // 2. Global account data first: rooms read m.direct and the ignore list.
    if let Some(ad) = &res.extensions.account_data {
        let mut account = c.account.borrow_mut();
        for raw in &ad.global {
            if let Ok(v) = serde_json::from_str::<Value>(raw.get())
                && let Some(t) = v.get("type").and_then(Value::as_str)
            {
                account.insert(t.to_owned(), v.get("content").cloned().unwrap_or(Value::Null));
            }
        }
        drop(account);
        // What every room's summary reads from: its change shows in all of them.
        const READ_BY_ROOMS: [&str; 3] = ["m.direct", "m.ignored_user_list", "m.push_rules"];
        if !ad.global.is_empty() {
            c.account_changed();
        }
        if ad.global.iter().any(|raw| serde_json::from_str::<TypeOnly>(raw.get()).is_ok_and(|t| READ_BY_ROOMS.contains(&t.kind.as_str()))) {
            applied.changed.extend(c.rooms.borrow().keys().cloned());
        }
    }

    // 3. Rooms.
    for (id, r) in &res.rooms {
        apply_room(c, id, r, &mut applied).await?;
    }
    if let Some(ad) = &res.extensions.account_data {
        for (id, events) in &ad.rooms {
            let mut rooms = c.rooms.borrow_mut();
            let Some(room) = rooms.get_mut(id) else { continue };
            for raw in events {
                if let Ok(v) = serde_json::from_str::<Value>(raw.get())
                    && let Some(t) = v.get("type").and_then(Value::as_str)
                {
                    room.rec.account_data.insert(t.to_owned(), v.get("content").cloned().unwrap_or(Value::Null));
                    room.dirty = true;
                    applied.changed.insert(id.clone());
                }
            }
        }
    }
    if let Some(rc) = &res.extensions.receipts {
        for (id, ev) in &rc.rooms {
            if apply_receipts(c, id, ev) {
                applied.changed.insert(id.clone());
            }
        }
    }
    if let Some(t) = &res.extensions.typing {
        for (id, ev) in &t.rooms {
            let users: Vec<String> = ev["content"]["user_ids"]
                .as_array()
                .into_iter()
                .flatten()
                .filter_map(|u| u.as_str())
                .filter(|u| *u != c.me)
                .map(str::to_owned)
                .collect();
            let changed = c.with_room_mut(id, |r| {
                let same = r.typing == users;
                r.typing = users.clone();
                !same
            });
            if changed == Some(true) {
                c.emit(&format!("typing:{id}"), "snapshot", &serde_json::to_string(&users)?);
            }
        }
    }
    if let Some(l) = res.lists.get("all") {
        c.sync.borrow_mut().list_count = l.count;
    }

    // 4. Store: rooms, events and where sync is, together.
    {
        let mut pos = c.sync.borrow_mut();
        pos.pos = Some(res.pos.clone());
        if to_device_since.is_some() {
            pos.to_device_since = to_device_since;
        }
    }
    let mut batch = Batch::default();
    batch.meta("sync", &*c.sync.borrow())?;
    if res.extensions.account_data.as_ref().is_some_and(|a| !a.global.is_empty()) {
        batch.meta("account", &*c.account.borrow())?;
    }
    c.persist(batch, false).await?;

    // 5. The UI.
    let was_loaded = c.list_loaded.get();
    if !was_loaded {
        let count = c.sync.borrow().list_count as usize;
        let known = c.rooms.borrow().len();
        if res.rooms.is_empty() || known >= count {
            c.list_loaded.set(true);
        }
    }
    if c.list_loaded.get() != was_loaded || first_batch {
        applied.changed.extend(c.rooms.borrow().keys().cloned());
    }
    c.refresh(&applied.changed);

    // 6. What the response set going: keys for new members, late keys, verification.
    for id in &applied.track {
        crypto::track_members(c, id).await;
    }
    crypto::after_sync(c, to_device, keys).await;
    crypto::pump(c);
    room::queue_backfills(c, &applied.changed);
    Ok(())
}

fn membership(r: &RoomResult) -> Option<Membership> {
    if let Some(m) = &r.membership {
        return Some(Membership::from_str(m));
    }
    if r.invite_state.is_some() || r.stripped_state.is_some() {
        return Some(Membership::Invited);
    }
    None
}

async fn apply_room(c: &Client, id: &str, r: &RoomResult<'_>, applied: &mut Applied) -> Result<()> {
    if !c.room_exists(id) {
        let rec = RoomRecord { id: id.to_owned(), ..Default::default() };
        c.rooms.borrow_mut().insert(id.to_owned(), RoomState::new(rec));
    }
    if !r.timeline.is_empty() {
        c.ensure_loaded(id).await?;
    }
    applied.changed.insert(id.to_owned());

    // Parse the timeline first, outside the room's borrow: decrypting awaits.
    let mut incoming: Vec<EvRecord> = Vec::with_capacity(r.timeline.len());
    for raw in &r.timeline {
        incoming.push(EvRecord { seq: 0, raw: raw.get().to_owned(), clear: None, shield: None, utd: None, txn: None, redacted_by: None });
    }
    for rec in incoming.iter_mut() {
        crypto::decrypt_record(c, id, rec).await;
    }

    let mut members_changed = false;
    let mut redactions: Vec<(String, String)> = Vec::new();
    {
        let mut rooms = c.rooms.borrow_mut();
        let room = rooms.get_mut(id).expect("inserted above");
        let rec = &mut room.rec;
        room.dirty = true;
        if let Some(m) = membership(r) {
            rec.membership = m;
        }
        if let Some(n) = &r.name {
            rec.server_name = n.as_str().map(str::to_owned);
        }
        if let Some(a) = &r.avatar {
            rec.server_avatar = a.as_str().map(str::to_owned);
        }
        if let Some(h) = &r.heroes {
            rec.heroes = h.clone();
        }
        if let Some(d) = r.is_dm {
            rec.is_dm = d;
        }
        if let Some(n) = r.joined_count {
            rec.joined_count = n;
        }
        if let Some(n) = r.invited_count {
            rec.invited_count = n;
        }
        if let Some(n) = r.bump_stamp {
            rec.bump_stamp = rec.bump_stamp.max(n);
        }
        if let Some(n) = r.notification_count {
            rec.notification_count = n;
        }
        if let Some(n) = r.highlight_count {
            rec.highlight_count = n;
        }
        if let Some(s) = r.invite_state.as_ref().or(r.stripped_state.as_ref()) {
            rec.stripped = s.iter().map(|e| e.get().to_owned()).collect();
        }
        for raw in &r.required_state {
            if let Ok(v) = serde_json::from_str::<Value>(raw.get())
                && let (Some(t), Some(k)) = (v.get("type").and_then(Value::as_str), v.get("state_key").and_then(Value::as_str))
            {
                if t == "m.room.member" {
                    members_changed = true;
                }
                rec.set_state(t, k, raw.get().to_owned());
            }
        }

        // The timeline: skip what's stored already; decide whether it continues the stored one.
        // A room opened with a longer timeline than the list's resends what's stored, with older
        // events before it: those go before what's stored, never after it.
        let known: std::collections::HashSet<String> = room.events().iter().map(|e| e.event_id.clone()).collect();
        let ids: Vec<Option<String>> = incoming.iter().map(|e| event_id_of(&e.raw)).collect();
        let is_known = |i: &Option<String>| i.as_ref().is_some_and(|i| known.contains(i));
        let first_known = ids.iter().position(is_known);
        let overlap = first_known.is_some();
        let (older, fresh): (Vec<EvRecord>, Vec<EvRecord>) = match (first_known, ids.iter().rposition(is_known)) {
            (Some(f), Some(l)) => {
                let mut v = incoming;
                let newer = v.split_off(l + 1);
                v.truncate(f);
                (v, newer)
            }
            _ => (Vec::new(), incoming),
        };
        if !older.is_empty()
            && let Some(anchor) = first_known.and_then(|f| ids[f].as_deref()).and_then(|a| room.events().iter().find(|e| e.event_id == a).map(|e| e.rec.seq))
        {
            let at_start = anchor == room.rec.first_seq;
            let gap = room.rec.gaps.iter().position(|g| g.before_seq == anchor);
            if at_start || gap.is_some() {
                let mut seq = anchor;
                let events = room.events.get_or_insert_with(Vec::new);
                for mut e in older.into_iter().rev() {
                    seq -= 1;
                    e.seq = seq;
                    let Some(ev) = Event::parse(e.clone()) else { continue };
                    if bumps(&ev) {
                        room.rec.activity = room.rec.activity.max(ev.ts);
                    }
                    crate::timeline::paginate::insert_sorted(events, Rc::new(ev));
                    room.unsaved.push(e);
                }
                match gap {
                    Some(g) => {
                        room.rec.gaps[g].before_seq = seq;
                        room.rec.gaps[g].token = r.prev_batch.clone();
                    }
                    None => {
                        room.rec.first_seq = seq;
                        room.rec.prev_batch = r.prev_batch.clone();
                        room.rec.reached_start = false;
                    }
                }
            }
        }
        let had_events = !room.events().is_empty();
        if !fresh.is_empty() || (r.limited && had_events && !overlap) {
            let rec = &mut room.rec;
            if !had_events {
                rec.prev_batch = r.prev_batch.clone();
                rec.reached_start = false;
                rec.first_seq = rec.next_seq;
            } else if r.limited && !overlap {
                // A hole between what's stored and this: a new run, the hole remembered.
                let start = rec.next_seq + GAP;
                rec.gaps.push(crate::model::Gap { before_seq: start, token: r.prev_batch.clone() });
                rec.next_seq = start;
            }
        }
        let events = room.events.get_or_insert_with(Vec::new);
        for mut e in fresh {
            e.seq = room.rec.next_seq;
            room.rec.next_seq += 1;
            if event_id_of(&e.raw).is_some_and(|i| c.sends.borrow().taken_back.contains(&i)) {
                e.redacted_by = Some("local".into());
                e.clear = None;
            }
            let Some(ev) = Event::parse(e.clone()) else { continue };
            if let Some(key) = &ev.state_key
                && !ev.redacted
            {
                if ev.kind == "m.room.member" {
                    members_changed = true;
                }
                room.rec.set_state(&ev.kind, key, ev.rec.raw.clone());
            }
            if ev.kind == "m.room.redaction" {
                let target = ev.content.get("redacts").and_then(Value::as_str).or_else(|| ev.unsigned.get("redacts").and_then(Value::as_str));
                let target = target.map(str::to_owned).or_else(|| serde_json::from_str::<Value>(&ev.rec.raw).ok().and_then(|v| v["redacts"].as_str().map(str::to_owned)));
                if let Some(t) = target {
                    c.sends.borrow_mut().taken_back.remove(&t);
                    redactions.push((t, ev.event_id.clone()));
                }
            }
            if bumps(&ev) {
                room.rec.activity = room.rec.activity.max(ev.ts);
            }
            // Our own send arriving: its echo is done.
            if ev.sender == c.me
                && let Some(txn) = ev.unsigned.get("transaction_id").and_then(Value::as_str)
            {
                e.txn = Some(txn.to_owned());
                c.sends.borrow_mut().arrived(id, txn, &ev.event_id);
            }
            if c.watched.borrow().contains(id) {
                c.emit(&format!("roomEvent:{id}"), "event", &crate::ops::widget_json(id, &ev).to_string());
            }
            room.unsaved.push(e.clone());
            events.push(Rc::new(Event::parse(e).expect("parsed above")));
        }
        // Keep the loaded tail bounded; the rest stays stored.
        let len = events.len();
        let open = c.views.borrow().values().any(|v| v.room == id);
        if !open && len > 2 * crate::client::TAIL {
            events.drain(..len - crate::client::TAIL);
        }
    }
    for (target, by) in redactions {
        apply_redaction(c, id, &target, &by);
    }
    if members_changed && c.with_room(id, |r| r.rec.is_encrypted()).unwrap_or(false) {
        applied.track.insert(id.to_owned());
    }
    Ok(())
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
        let Some(ev) = r.find(target).cloned() else { return };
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
    let Some(content) = ev.get("content").and_then(Value::as_object) else { return false };
    let mut rooms = c.rooms.borrow_mut();
    let Some(room) = rooms.get_mut(id) else { return false };
    let pos: std::collections::HashMap<String, i64> = room.events().iter().map(|e| (e.event_id.clone(), e.rec.seq)).collect();
    let mut changed = false;
    for (event_id, types) in content {
        for kind in ["m.read", "m.read.private"] {
            let Some(users) = types.get(kind).and_then(Value::as_object) else { continue };
            if kind == "m.read.private" && !users.contains_key(&c.me) {
                continue;
            }
            for (user, r) in users {
                let thread = r.get("thread_id").and_then(Value::as_str).map(str::to_owned);
                // Only the main timeline's (or unthreaded) receipts place someone in a chat.
                if thread.as_deref().is_some_and(|t| t != "main") {
                    continue;
                }
                let ts = r.get("ts").and_then(Value::as_u64).unwrap_or(0);
                let newer = match room.rec.receipts.get(user) {
                    None => true,
                    Some(old) => match (pos.get(event_id), pos.get(&old.event_id)) {
                        (Some(a), Some(b)) => a > b,
                        (Some(_), None) => true,
                        (None, Some(_)) => false,
                        (None, None) => ts >= old.ts,
                    },
                };
                if newer && room.rec.receipts.get(user).map(|o| &o.event_id) != Some(event_id) {
                    room.rec.receipts.insert(user.clone(), Receipt { event_id: event_id.clone(), ts, thread });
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
    let since = stored.as_ref().and_then(|p| p.to_device_since.clone()).or_else(|| c.sync.borrow().to_device_since.clone());
    let body = json!({
        "conn_id": "notifications",
        "lists": {},
        "extensions": {
            "to_device": { "enabled": true, "since": since, "limit": 300 },
            "e2ee": { "enabled": true },
        }
    });
    let bytes = serde_json::to_vec(&body)?;
    let res = c.api.send("POST", &format!("{PATH}?timeout=0"), Some(&bytes), Some("application/json"), 10_000).await?;
    if !(200..300).contains(&res.status) {
        return Err(crate::api::server_error(res.status, &res.body, None));
    }
    let r: Response = serde_json::from_slice(&res.body)?;
    let next = r.extensions.to_device.as_ref().map(|t| t.next_batch.clone());
    crypto::receive_sync(
        c,
        r.extensions.to_device.as_ref().map(|t| t.events.as_slice()).unwrap_or(&[]),
        r.extensions.e2ee.as_ref().map(|e| (&e.device_lists.changed, &e.device_lists.left)),
        r.extensions.e2ee.as_ref().map(|e| &e.device_one_time_keys_count),
        r.extensions.e2ee.as_ref().and_then(|e| e.device_unused_fallback_key_types.as_ref()),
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
