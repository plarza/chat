//! Message search on this device: the server can't search encrypted chats. Every stored
//! message is searchable; each chat's last three months are read into the store in the
//! background, once, so there's something to search.

use std::collections::{BTreeSet, HashMap};

use serde_json::{Value, json};
use unicode_normalization::UnicodeNormalization;

use crate::client::Client;
use crate::error::Result;
use crate::model::{Event, EvRecord, Membership};
use crate::{rt, timeline, timeline::paginate};

const BACK_MS: u64 = 90 * 24 * 3_600_000;
const MAX_PER_ROOM: usize = 4000;

pub struct Doc {
    pub room: String,
    pub event_id: String,
    pub sender: String,
    pub ts: u64,
    pub text: String,
    pub plain: String,
    /// Its custom emoji, by shortcode to mxc (from its HTML, kept only when it has any).
    pub emotes: Option<Value>,
}

#[derive(Default)]
pub struct Index {
    pub docs: HashMap<String, Doc>,
}

thread_local! {
    static INDEX: std::cell::RefCell<Option<Index>> = const { std::cell::RefCell::new(None) };
}

pub fn fold(s: &str) -> String {
    s.nfd().filter(|c| !unicode_normalization::char::is_combining_mark(*c)).collect::<String>().to_lowercase()
}

fn doc(room: &str, ev: &Event) -> Option<Doc> {
    if ev.redacted || ev.event_id.is_empty() || timeline::is_edit(ev) {
        return None;
    }
    let c = &ev.content;
    let text = match ev.kind.as_str() {
        "m.room.message" => {
            let body = c["body"].as_str()?;
            match c["msgtype"].as_str() {
                Some("m.image") | Some("m.video") | Some("m.audio") | Some("m.file") => {
                    let f = c["filename"].as_str();
                    if f.is_some_and(|f| f != body) { body.to_owned() } else { return None }
                }
                _ => body.to_owned(),
            }
        }
        "m.poll.start" | "org.matrix.msc3381.poll.start" => {
            let p = c.get("m.poll").or_else(|| c.get("org.matrix.msc3381.poll.start"))?;
            p["question"]["m.text"][0]["body"].as_str().or(p["question"]["org.matrix.msc1767.text"].as_str()).or(p["question"]["body"].as_str())?.to_owned()
        }
        _ => return None,
    };
    let text = text.trim().to_owned();
    if text.is_empty() {
        return None;
    }
    let emotes = if c["format"] == "org.matrix.custom.html" { c["formatted_body"].as_str().filter(|h| h.contains("data-mx-emoticon")).and_then(emotes_in) } else { None };
    Some(Doc { room: room.to_owned(), event_id: ev.event_id.clone(), sender: ev.sender.clone(), ts: ev.ts, plain: fold(&text), text, emotes })
}

/// Adds stored events to the index, once it's built.
pub fn add(room: &str, recs: &[EvRecord]) {
    INDEX.with(|i| {
        let mut i = i.borrow_mut();
        let Some(idx) = i.as_mut() else { return };
        for r in recs {
            let Some(ev) = Event::parse(r.clone()) else { continue };
            // An edit replaces what's indexed for what it edits.
            if let Some(("m.replace", target)) = ev.relates_to()
                && let Some(nc) = ev.content.get("m.new_content")
                && let Some(d) = idx.docs.get_mut(target)
                && let Some(b) = nc["body"].as_str()
            {
                d.text = b.to_owned();
                d.plain = fold(b);
                continue;
            }
            if ev.redacted {
                idx.docs.remove(&ev.event_id);
                continue;
            }
            if let Some(d) = doc(room, &ev) {
                idx.docs.insert(d.event_id.clone(), d);
            }
        }
    });
}

async fn build(c: &Client) -> Result<()> {
    if INDEX.with(|i| i.borrow().is_some()) {
        return Ok(());
    }
    // A room at a time: only one room's events are read out at once.
    let rooms: Vec<String> = c.rooms.borrow().keys().cloned().collect();
    let mut idx = Index::default();
    let mut edits = Vec::new();
    for room in rooms {
        for rec in c.store.room_events(&room).await? {
            let Some(ev) = Event::parse(rec) else { continue };
            if timeline::is_edit(&ev) {
                edits.push(ev);
            } else if let Some(d) = doc(&room, &ev) {
                idx.docs.insert(d.event_id.clone(), d);
            }
        }
    }
    for e in edits {
        if let Some(("m.replace", target)) = e.relates_to()
            && let Some(d) = idx.docs.get_mut(target)
            && let Some(b) = e.content["m.new_content"]["body"].as_str()
        {
            d.text = b.to_owned();
            d.plain = fold(b);
        }
    }
    INDEX.with(|i| *i.borrow_mut() = Some(idx));
    Ok(())
}

/// Custom emoji in a message's HTML, by shortcode (":box:") to mxc.
pub fn emotes_in(html: &str) -> Option<Value> {
    let mut out = serde_json::Map::new();
    let mut rest = html;
    while let Some(at) = rest.find("<img") {
        let tag_end = rest[at..].find('>').map(|e| at + e).unwrap_or(rest.len());
        let tag = &rest[at..tag_end];
        if tag.contains("data-mx-emoticon") {
            let attr = |name: &str| -> Option<String> {
                let i = tag.find(&format!("{name}=\""))? + name.len() + 2;
                let j = tag[i..].find('"')? + i;
                Some(tag[i..j].replace("&quot;", "\"").replace("&amp;", "&").replace("&lt;", "<").replace("&gt;", ">"))
            };
            if let (Some(src), Some(alt)) = (attr("src"), attr("alt").or_else(|| attr("title"))) {
                out.insert(alt, src.into());
            }
        }
        rest = &rest[tag_end.min(rest.len())..];
        if rest.is_empty() {
            break;
        }
    }
    if out.is_empty() { None } else { Some(Value::Object(out)) }
}

pub async fn search_messages(c: &Client, term: &str, room: Option<&str>, limit: usize) -> Result<Value> {
    let words: Vec<String> = fold(term).split_whitespace().map(str::to_owned).collect();
    if words.is_empty() {
        return Ok(json!([]));
    }
    build(c).await?;
    let derived = c.derived();
    let ignored = &derived.ignored;
    let hits: Vec<Value> = INDEX.with(|i| {
        let i = i.borrow();
        let Some(idx) = i.as_ref() else { return vec![] };
        let mut scored: Vec<(&Doc, u32)> = Vec::new();
        for d in idx.docs.values() {
            if room.is_some_and(|r| r != d.room) || ignored.contains(&d.sender) {
                continue;
            }
            let mut score = 0;
            for w in &words {
                let Some(at) = d.plain.find(w.as_str()) else {
                    score = 0;
                    break;
                };
                let start = at == 0 || d.plain[..at].chars().last().is_none_or(|ch| !ch.is_alphanumeric());
                score += if start { 2 } else { 1 };
            }
            if score > 0 {
                scored.push((d, score));
            }
        }
        scored.sort_by(|a, b| b.1.cmp(&a.1).then(b.0.ts.cmp(&a.0.ts)));
        scored
            .into_iter()
            .take(limit)
            .map(|(d, _)| {
                let (name, avatar) = c.with_room(&d.room, |r| {
                    let (n, a, _) = timeline::profile(&r.rec, &d.sender);
                    (n, a)
                }).unwrap_or((None, None));
                let mut v = json!({ "roomId": d.room, "eventId": d.event_id, "senderId": d.sender, "ts": d.ts, "text": d.text });
                if let Some(n) = name {
                    v["senderName"] = n.into();
                }
                if let Some(a) = avatar {
                    v["senderAvatar"] = a.into();
                }
                if let Some(e) = &d.emotes {
                    v["emotes"] = e.clone();
                }
                v
            })
            .collect()
    });
    Ok(Value::Array(hits))
}

/// Reads back through one room's history for `term`, reporting on `search:<id>` as it goes.
pub async fn search_room(c: &Client, id: &str, room: &str, term: &str, max: usize) -> Result<()> {
    c.searches.borrow_mut().insert(id.to_owned());
    let words: Vec<String> = fold(term).split_whitespace().map(str::to_owned).collect();
    let report = |done: bool, complete: bool| {
        let (results, scanned) = c
            .with_room(room, |r| {
                let fetched: Vec<_> = vec![];
                let agg = timeline::aggregate(r.events(), &fetched);
                let derived = c.derived();
                let cx = timeline::Ctx { c, room: r, agg: &agg, ignored: &derived.ignored };
                let mut hits: Vec<Value> = r
                    .events()
                    .iter()
                    .filter(|e| timeline::shown(e) && !e.is_state())
                    .filter(|e| doc(room, e).is_some_and(|d| words.iter().all(|w| d.plain.contains(w.as_str()))))
                    .map(|e| timeline::event_item(&cx, e, vec![]))
                    .collect();
                hits.reverse();
                hits.truncate(200);
                (hits, r.events().len())
            })
            .unwrap_or_default();
        c.emit(&format!("search:{id}"), "event", &json!({ "results": results, "scanned": scanned, "done": done, "complete": complete }).to_string());
    };
    let mut complete = false;
    let out = async {
        c.ensure_loaded(room).await?;
        report(false, false);
        while !complete && c.searches.borrow().contains(id) && c.with_room(room, |r| r.events().len()).unwrap_or(0) < max {
            complete = paginate::back(c, room, 100).await?;
            report(false, complete);
        }
        Ok(())
    }
    .await;
    report(true, complete);
    c.searches.borrow_mut().remove(id);
    out
}

/// Reads each chat's last three months into the store, most recent chats first, one at a time.
pub fn read_history(c: &Client) {
    let c = c.clone();
    rt::spawn(async move {
        // After the first sync has brought the list in, and a moment for what the UI asks first.
        while !c.list_loaded.get() || c.sync.borrow().pos.is_none() {
            if c.stopped.get() {
                return;
            }
            rt::sleep(1_000).await;
        }
        rt::sleep(3_000).await;
        let done: BTreeSet<String> = c.store.meta("history_read").await.ok().flatten().unwrap_or_default();
        let mut rooms: Vec<(u64, String)> = c
            .rooms
            .borrow()
            .values()
            .filter(|r| r.rec.membership == Membership::Joined && !r.rec.is_space() && !done.contains(&r.rec.id))
            .map(|r| (r.rec.activity, r.rec.id.clone()))
            .collect();
        rooms.sort_by_key(|r| std::cmp::Reverse(r.0));
        let since = rt::now_ms().saturating_sub(BACK_MS);
        let mut finished = done;
        for (_, room) in rooms {
            if c.stopped.get() {
                return;
            }
            let _ = c.ensure_loaded(&room).await;
            for _ in 0..(MAX_PER_ROOM / 100) {
                let (oldest, count) = c.with_room(&room, |r| (r.events().first().map(|e| e.ts).unwrap_or(u64::MAX), r.events().len())).unwrap_or((0, MAX_PER_ROOM));
                if oldest < since || count >= MAX_PER_ROOM {
                    break;
                }
                match paginate::back_quietly(&c, &room, 100).await {
                    Ok(true) | Err(_) => break,
                    Ok(false) => {}
                }
                rt::sleep(150).await;
            }
            // What was read stays stored; only the newest stays in memory.
            let open = c.views.borrow().values().any(|v| v.room == room);
            if !open {
                c.with_room_mut(&room, |r| {
                    if let Some(evs) = r.events.as_mut()
                        && evs.len() > crate::client::TAIL
                    {
                        evs.drain(..evs.len() - crate::client::TAIL);
                    }
                });
            }
            finished.insert(room);
            let mut b = crate::store::Batch::default();
            if b.meta(&c.store, "history_read", &finished).is_ok() {
                let _ = c.store.commit(b, false).await;
            }
            rt::sleep(500).await;
        }
    });
}

