//! A view is a projection of a server-ordered event run. Store positions for receipts,
//! and a separate stream of displayable rows. A normal sync extends both. A prepend,
//! decryption, redaction, or gap change reindexes the run, reusing immutable rows.
use super::*;
use std::collections::{BTreeSet, HashSet};
use std::rc::Rc;

#[derive(Default)]
pub struct Projection {
    indexed: usize,
    revision: Option<(u64, u64, u64, i64)>,
    positions: HashMap<String, usize>,
    slots: Vec<Slot>,
    start: usize,
    relations: HashMap<String, Vec<Ev>>,
    folded: HashMap<String, Agg>,
    pending: HashSet<String>,
    readers: HashMap<usize, Vec<(String, u64)>>,
}

struct Slot {
    at: usize,
    day: Option<(String, u64)>,
    item: Option<(Ev, Item)>,
}

impl Projection {
    fn invalidate(&mut self, at: usize) {
        if let Ok(i) = self.slots.binary_search_by_key(&at, |s| s.at) {
            self.slots[i].item = None;
        }
    }

    fn index(
        &mut self,
        base: &[Ev],
        kind: &ViewKind,
        ignored: &BTreeSet<String>,
        pending: Vec<Ev>,
    ) {
        let mut dirty = std::mem::take(&mut self.pending);
        for (at, e) in base.iter().enumerate().skip(self.indexed) {
            self.positions.insert(e.event_id.clone(), at);
            if !e.redacted
                && let Some((_, target)) = e.relates_to()
            {
                self.relations
                    .entry(target.to_owned())
                    .or_default()
                    .push(e.clone());
                dirty.insert(target.to_owned());
            }
            // An original can arrive after its revisions.
            if self.relations.contains_key(&e.event_id) {
                dirty.insert(e.event_id.clone());
            }
            if !shown(e) || ignored.contains(&e.sender) {
                continue;
            }
            let visible = match kind {
                ViewKind::Room => e.thread_root().is_none(),
                ViewKind::Thread(root) => e.event_id == *root || e.thread_root() == Some(root),
                ViewKind::Pinned(_) => true,
                ViewKind::Around(w) => e.thread_root().is_none() || e.event_id == w.target,
                ViewKind::Opening => false,
            };
            if visible {
                self.slots.push(Slot {
                    at,
                    day: None,
                    item: None,
                });
            }
        }
        self.indexed = base.len();
        for e in &pending {
            if let Some((_, id)) = e.relates_to() {
                self.pending.insert(id.to_owned());
                dirty.insert(id.to_owned());
            }
        }
        for id in dirty {
            let mut relations = self.relations.get(&id).cloned().unwrap_or_default();
            relations.extend(
                pending
                    .iter()
                    .filter(|e| e.relates_to().is_some_and(|(_, target)| target == id))
                    .cloned(),
            );
            let original = self.positions.get(&id).copied();
            if let Some(at) = original {
                self.invalidate(at);
            }
            let originals = original
                .map(|at| std::slice::from_ref(&base[at]))
                .unwrap_or_default();
            if let Some(agg) = aggregate(originals, &relations).remove(&id) {
                self.folded.insert(id, agg);
            } else {
                self.folded.remove(&id);
            }
        }
    }

    // Map each receipt to the nearest preceding visible row (including receipts on
    // folded events). Only the previous and new owners of a changed receipt redraw.
    fn receipts(&mut self, base: &[Ev], cx: &Inner, room: &RoomState, ignored: &BTreeSet<String>) {
        let mut readers: HashMap<usize, Vec<(String, u64)>> = HashMap::new();
        for (user, receipt) in &room.rec.receipts {
            if *user == cx.me || ignored.contains(user) {
                continue;
            }
            let Some(pos) = self.positions.get(&receipt.event_id) else {
                continue;
            };
            let Some(i) = self.slots.partition_point(|s| s.at <= *pos).checked_sub(1) else {
                continue;
            };
            if base[self.slots[i].at].sender != *user {
                readers
                    .entry(i)
                    .or_default()
                    .push((user.clone(), receipt.ts));
            }
        }
        for group in readers.values_mut() {
            group.sort_by_key(|r| std::cmp::Reverse(r.1));
        }
        for &i in readers.keys().chain(self.readers.keys()) {
            if readers.get(&i) != self.readers.get(&i) {
                self.slots[i].item = None;
            }
        }
        self.readers = readers;
    }
}

pub fn items(c: &Client, view: &mut View) -> Vec<Item> {
    let rooms = c.rooms.borrow();
    let Some(room) = rooms.get(&view.room) else {
        return vec![];
    };
    let derived = c.derived();
    let ignored = &derived.ignored;
    let main = matches!(view.kind, ViewKind::Room);
    let from = chunks::shown_from(&room.rec);
    let run = room.events();
    let live = &run[run.partition_point(|e| e.rec.seq < from)..];
    let mut thread = None;
    let base: Cow<[Ev]> = match &view.kind {
        ViewKind::Opening => return vec![],
        ViewKind::Pinned(events) => Cow::Borrowed(events),
        ViewKind::Around(window) => Cow::Borrowed(&window.events),
        ViewKind::Room => Cow::Borrowed(live),
        ViewKind::Thread(root) => {
            thread = Some(root.as_str());
            let mut events = live.to_vec();
            if let Some(t) = c.threads.borrow().get(root) {
                t.merge(root, &mut events);
            }
            if !events.iter().any(|e| e.event_id == *root)
                && let Some(e) = room
                    .find(root)
                    .cloned()
                    .or_else(|| c.fetched.borrow().get(root).cloned().flatten())
            {
                events.insert(0, e);
            }
            Cow::Owned(events)
        }
    };

    let p = &mut view.projection;
    let stamp = (room.revision, room.rec.state_ver, derived.generation, from);
    if !main || p.revision != Some(stamp) || p.indexed > base.len() {
        // Positions can move wholesale during a prepend. Reuse only rows whose
        // event object, room state and inputs are still identical.
        let old = std::mem::take(p);
        p.revision = Some(stamp);
        p.index(&base, &view.kind, ignored, vec![]);
        if old
            .revision
            .is_some_and(|(_, state, generation, _)| (state, generation) == (stamp.1, stamp.2))
        {
            for (i, slot) in old.slots.into_iter().enumerate().skip(old.start) {
                let Some((ev, item)) = slot.item else {
                    continue;
                };
                if old.readers.contains_key(&i)
                    || old.folded.contains_key(&ev.event_id)
                    || p.folded.contains_key(&ev.event_id)
                {
                    continue;
                }
                let Some(&at) = p.positions.get(&ev.event_id) else {
                    continue;
                };
                if Rc::ptr_eq(&ev, &base[at])
                    && let Ok(i) = p.slots.binary_search_by_key(&at, |s| s.at)
                {
                    p.slots[i].day = slot.day;
                    p.slots[i].item = Some((ev, item));
                }
            }
        }
    }
    p.index(
        &base,
        &view.kind,
        ignored,
        c.sends.borrow().pending_folds(&view.room, &c.me),
    );
    p.receipts(&base, c, room, ignored);
    let cx = Ctx {
        c,
        room,
        agg: &p.folded,
        ignored,
        base: &base,
        positions: &p.positions,
    };
    let start = if main {
        p.slots.len().saturating_sub(view.window)
    } else {
        0
    };
    for slot in &mut p.slots[p.start.min(start)..start] {
        slot.item = None;
        slot.day = None;
    }
    p.start = start;
    let mut out = Vec::with_capacity(p.slots.len() - start + 8);
    if main && start == 0 && chunks::complete(&room.rec) && room.floor <= from
        || matches!(&view.kind, ViewKind::Around(w) if w.start.is_none())
    {
        out.push(diff::item(
            "start".into(),
            r#"{"kind":"start","id":"start"}"#.into(),
        ));
    }
    let marker = room
        .rec
        .account_data
        .get("m.fully_read")
        .and_then(|v| v["event_id"].as_str())
        .and_then(|id| p.positions.get(id))
        .map(|pos| p.slots.partition_point(|s| s.at <= *pos))
        .filter(|&i| main && i > start && p.slots[i..].iter().any(|s| base[s.at].sender != c.me));

    let mut last_day = String::new();
    let mut days = HashMap::new();
    for (i, slot) in p.slots.iter_mut().enumerate().skip(start) {
        let ev = &base[slot.at];
        let (day, midnight) = slot.day.get_or_insert_with(|| day_of(ev.ts));
        if day != &last_day {
            push_day(&mut out, &mut days, day, *midnight);
            last_day.clone_from(day);
        }
        if let Some((_, item)) = &slot.item {
            out.push(item.clone());
        } else {
            let row = event_item(&cx, ev, p.readers.get(&i).cloned().unwrap_or_default());
            fetch_quote(c, &view.room, &row);
            let item = diff::item(
                row["id"].as_str().unwrap_or_default().to_owned(),
                row.to_string(),
            );
            // Embedded previews also depend on asynchronously fetched content.
            if ev.reply_to().is_none() && row.get("thread").is_none() {
                slot.item = Some((ev.clone(), item.clone()));
            }
            out.push(item);
        }
        if marker == Some(i + 1) {
            out.push(diff::item(
                "readMarker".into(),
                r#"{"kind":"readMarker","id":"readMarker"}"#.into(),
            ));
        }
    }
    if main || thread.is_some() {
        for echo in c.sends.borrow().messages(&view.room, thread) {
            if out.iter().any(|item| item.id == echo.id) {
                continue;
            }
            let (day, midnight) = day_of(echo.ts);
            if day != last_day {
                push_day(&mut out, &mut days, &day, midnight);
                last_day = day;
            }
            let row = send::echo_item(&cx, &echo);
            fetch_quote(c, &view.room, &row);
            out.push(diff::item(echo.id, row.to_string()));
        }
    }
    out
}
