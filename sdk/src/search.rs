//! Message search on this device, across every chat's whole history (`history` reads it all
//! in), encrypted chats too: the store's full-text index, kept as events are stored.

use std::collections::BTreeMap;

use aza_store::Change;
use serde_json::Value;

use crate::client::Client;
use crate::error::Result;
use crate::model::{EvRecord, Event};
use crate::room::Emote;
use crate::rows::{self, Cells, Shown};
use crate::store::{Is, Request, Text};
use crate::timeline;

/// What a message says, to search: its body, a caption, a poll's question.
fn text(kind: &str, c: &Value) -> Option<String> {
    let text = match kind {
        "m.room.message" => {
            let body = c["body"].as_str()?;
            match c["msgtype"].as_str() {
                // A file's body is its name, unless it has a caption.
                Some("m.image") | Some("m.video") | Some("m.audio") | Some("m.file") => {
                    let f = c["filename"].as_str();
                    if f.is_some_and(|f| f != body) {
                        body
                    } else {
                        return None;
                    }
                }
                _ => body,
            }
        }
        "m.poll.start" | "org.matrix.msc3381.poll.start" => {
            let p = c
                .get("m.poll")
                .or_else(|| c.get("org.matrix.msc3381.poll.start"))?;
            p["question"]["m.text"][0]["body"]
                .as_str()
                .or(p["question"]["org.matrix.msc1767.text"].as_str())
                .or(p["question"]["body"].as_str())?
        }
        _ => return None,
    };
    let text = text.trim();
    (!text.is_empty()).then(|| text.to_owned())
}

/// What storing this event does to the search index.
pub fn text_of(rec: &EvRecord, ev: &Event) -> Option<Text> {
    if ev.event_id.is_empty() || ev.redacted {
        return None;
    }
    if ev.kind == "m.room.redaction" {
        let target = ev.content["redacts"]
            .as_str()
            .or_else(|| ev.unsigned.get("redacts").and_then(Value::as_str));
        let target = target.map(str::to_owned).or_else(|| {
            serde_json::from_str::<Value>(&rec.raw).ok()?["redacts"]
                .as_str()
                .map(str::to_owned)
        })?;
        return Some(Text::Relation { target });
    }
    if let Some(("m.replace", target)) = ev.relates_to() {
        return Some(Text::Relation {
            target: target.to_owned(),
        });
    }
    let (body, emotes) = indexed(&ev.kind, &ev.content)?;
    Some(Text::Put {
        sender: ev.sender.clone(),
        ts: ev.ts,
        body,
        emotes,
    })
}

pub fn indexed(kind: &str, c: &Value) -> Option<(String, Option<String>)> {
    let body = text(kind, c)?;
    let emotes = (c["format"] == "org.matrix.custom.html")
        .then(|| {
            c["formatted_body"]
                .as_str()
                .filter(|h| h.contains("data-mx-emoticon"))
                .and_then(emotes_in)
        })
        .flatten()
        .and_then(|e| serde_json::to_string(&e).ok());
    Some((body, emotes))
}

/// Custom emoji in a message's HTML, by shortcode (":box:") to mxc.
pub fn emotes_in(html: &str) -> Option<BTreeMap<String, String>> {
    let mut out = BTreeMap::new();
    let mut rest = html;
    while let Some(at) = rest.find("<img") {
        let tag_end = rest[at..].find('>').map(|e| at + e).unwrap_or(rest.len());
        let tag = &rest[at..tag_end];
        if tag.contains("data-mx-emoticon") {
            let attr = |name: &str| -> Option<String> {
                let i = tag.find(&format!("{name}=\""))? + name.len() + 2;
                let j = tag[i..].find('"')? + i;
                Some(
                    tag[i..j]
                        .replace("&quot;", "\"")
                        .replace("&amp;", "&")
                        .replace("&lt;", "<")
                        .replace("&gt;", ">"),
                )
            };
            if let (Some(src), Some(alt)) = (attr("src"), attr("alt").or_else(|| attr("title"))) {
                out.insert(alt, src);
            }
        }
        rest = &rest[tag_end.min(rest.len())..];
        if rest.is_empty() {
            break;
        }
    }
    (!out.is_empty()).then_some(out)
}

/// The cursor is the clients' to hand back, not to read. A string keeps all 64 bits in JavaScript.
#[derive(serde::Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
pub struct Query {
    term: String,
    room_ids: Option<Vec<String>>,
    before: Option<String>,
    /// Results already shown, to look at again while history is still arriving.
    #[serde(default)]
    showing: u32,
    limit: Option<u32>,
    /// Reads a missing page of history first.
    #[serde(default)]
    advance: bool,
    /// Only what they said; from a moment on, and before another; only what is one of these. Any of
    /// them is enough without a term.
    sender: Option<String>,
    from: Option<u64>,
    to: Option<u64>,
    #[serde(default)]
    kinds: Vec<Is>,
}

/// A message found.
#[derive(Clone, Debug, PartialEq)]
pub struct Found {
    hit: crate::store::Hit,
    /// Nothing can come in before it any more: where the next page starts.
    settled: bool,
    name: Option<String>,
    avatar: Option<String>,
}

impl Shown for Found {
    const COLUMNS: usize = 9;
    fn put(&self, r: &mut Cells) {
        r.text(&self.hit.id);
        r.text(&self.hit.room);
        r.text(&self.hit.sender);
        r.some(self.name.as_deref());
        r.some(self.avatar.as_deref());
        r.int(self.hit.ts as i64);
        r.text(&self.hit.body);
        let emotes: BTreeMap<String, String> = self.hit.emotes.as_deref().and_then(|e| serde_json::from_str(e).ok()).unwrap_or_default();
        r.list(&emotes.into_iter().map(|(code, mxc)| Emote(code, mxc)).collect::<Vec<_>>());
        r.some(self.settled.then(|| self.hit.cursor.to_string()).as_deref());
    }
}

/// What a found photo or video is shown with.
struct Still(Option<String>);

impl Shown for Still {
    const COLUMNS: usize = 1;
    fn put(&self, r: &mut Cells) {
        r.some(self.0.as_deref());
    }
}

/// A page of results, newest first. The first page never waits for history: a search on screen
/// asks for another step, which reads at most one missing page, so none is left running when it's
/// closed. View 1 says whether there are more, and whether history is still arriving.
pub async fn search(c: &Client, query: Query, js: bool) -> Result<Vec<Change>> {
    let before = query.before.as_deref().map(str::parse::<i64>).transpose().map_err(|_| crate::error::Error::invalid("Invalid search cursor"))?;
    let limit = query.limit.unwrap_or(100);
    let answer = |found: &[Found], more: bool, pending: bool| {
        vec![rows::whole(found, js), rows::about(js, 2, |r| {
            r.int(more.into());
            r.int(pending.into());
        })]
    };
    let request = Request { term: query.term, before, sender: query.sender, from: query.from, to: query.to, is: query.kinds, ..Default::default() };
    if (request.term.trim().is_empty() && !request.narrow()) || limit == 0 {
        return Ok(answer(&[], false, false));
    }
    let ignored = c.derived().ignored.clone();
    let rooms = query.room_ids.or_else(|| {
        let list = &c.list.borrow().order;
        (list.len() != c.rooms.borrow().len()).then(|| list.iter().map(|r| r.id.clone()).collect())
    });
    // While history still arrives, results can come in between those shown: they're looked at
    // again until it's all here.
    let showing = if before.is_some() { 0 } else { query.showing };
    let count = limit.saturating_add(showing);
    let pending = || if before.is_none() { crate::history::pending(c, rooms.as_deref()) } else { None };
    if query.advance
        && let Some(id) = pending()
    {
        crate::history::more(c, id).await?;
    }
    let reading = pending().is_some();
    let stills = !request.is.is_empty();
    let mut hits = c.store.find(Request { rooms: rooms.clone(), ignored, limit: count.saturating_add(1), ..request }, !reading).await?;
    let more = reading || hits.len() > count as usize;
    hits.truncate(count as usize);
    // Row numbers go by eighths of a second, and a burst runs past its own: within the page what
    // was sent decides, and the next page starts below all of it.
    let next = hits.last().map(|h| h.cursor);
    hits.sort_by_key(|h| std::cmp::Reverse(h.ts));
    if let (Some(last), Some(next)) = (hits.last_mut(), next) {
        last.cursor = next;
    }
    let found: Vec<Found> = hits
        .into_iter()
        .map(|hit| {
            let (name, avatar) = c.with_room(&hit.room, |r| timeline::profile(&r.rec, &hit.sender)).map(|p| (p.0, p.1)).unwrap_or_default();
            Found { hit, settled: !reading, name, avatar }
        })
        .collect();
    let mut changes = answer(&found, more, reading);
    // View 2, only where a kind was asked for: their pictures, one for each.
    if stills {
        let all: Vec<Still> = found.iter().map(|f| Still(f.hit.still.clone())).collect();
        changes.push(Change { view: 2, ..rows::whole(&all, js) });
    }
    Ok(changes)
}
