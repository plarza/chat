//! Message search on this device, across every chat's whole history (`history` reads it all
//! in), encrypted chats too: the store's full-text index, kept as events are stored.

use serde_json::{Value, json};
use unicode_normalization::UnicodeNormalization;

use crate::client::Client;
use crate::error::Result;
use crate::model::{EvRecord, Event};
use crate::store::Text;
use crate::timeline;

/// Lower case, accents aside: what search compares.
pub fn fold(s: &str) -> String {
    if s.is_ascii() {
        return s.to_ascii_lowercase();
    }
    s.nfd()
        .filter(|c| !unicode_normalization::char::is_combining_mark(*c))
        .collect::<String>()
        .to_lowercase()
}

/// The words someone searched for, as the index compares them.
pub fn words(term: &str) -> Vec<String> {
    fold(term).split_whitespace().map(str::to_owned).collect()
}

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
        .map(|e| e.to_string());
    Some((body, emotes))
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
                Some(
                    tag[i..j]
                        .replace("&quot;", "\"")
                        .replace("&amp;", "&")
                        .replace("&lt;", "<")
                        .replace("&gt;", ">"),
                )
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
    if out.is_empty() {
        None
    } else {
        Some(Value::Object(out))
    }
}

/// The cursor is opaque to both clients. A string preserves all 64 bits in JavaScript.
#[derive(serde::Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
pub struct Query {
    term: String,
    room_ids: Option<Vec<String>>,
    before: Option<String>,
    /// Visible results to recheck while history is still arriving.
    #[serde(default)]
    showing: u32,
    limit: Option<u32>,
    #[serde(default)]
    advance: bool,
}

/// `searchPage` never waits for the archive on its first request. The client
/// can request another step while the search is visible. A step reads at
/// most one missing page, so there is no long-running search to orphan on
/// cancellation. Older consumers of `searchMessages` keep their array API.
pub async fn search_messages(c: &Client, query: Query, paged: bool) -> Result<Value> {
    let words = words(&query.term);
    let before = query
        .before
        .as_deref()
        .map(str::parse::<i64>)
        .transpose()
        .map_err(|_| crate::error::Error::invalid("Invalid search cursor"))?;
    let limit = query.limit.unwrap_or(100);
    if words.is_empty() || limit == 0 {
        return Ok(if paged {
            json!({"hits":[],"more":false,"pending":false})
        } else {
            json!([])
        });
    }

    let ignored = c.derived().ignored.clone();
    let rooms = query.room_ids.or_else(|| {
        let list = &c.list.borrow().order;
        (list.len() != c.rooms.borrow().len()).then(|| list.iter().map(|r| r.id.clone()).collect())
    });
    // When history is still changing, hits can appear in the middle of
    // earlier results. Re-evaluate the visible prefix until the scope settles.
    let showing = if before.is_some() { 0 } else { query.showing };
    let count = limit.saturating_add(showing);
    let scope = rooms.as_deref();
    let pending = || {
        before
            .is_none()
            .then(|| crate::history::pending(c, scope))
            .flatten()
    };
    if paged
        && query.advance
        && let Some(id) = pending()
    {
        crate::history::more(c, id).await?;
    }
    let (mut found, stable) = loop {
        let reading = pending().is_some();
        let hits = c
            .store
            .search(
                words.clone(),
                rooms.clone(),
                ignored.clone(),
                before,
                count.saturating_add(u32::from(paged)),
            )
            .await?;
        if paged || !reading || hits.len() > showing as usize {
            break (hits, !reading);
        }
        if let Some(id) = pending() {
            crate::history::more(c, id).await?;
        }
    };
    let more = !stable || found.len() > count as usize;
    found.truncate(count as usize);
    let hits: Vec<Value> = found
        .into_iter()
        .map(|h| {
            let (name, avatar) = c.with_room(&h.room, |r| {
                let (n, a, _) = timeline::profile(&r.rec, &h.sender);
                (n, a)
            }).unwrap_or((None, None));
            let mut v = json!({ "roomId": h.room, "eventId": h.id, "senderId": h.sender, "ts": h.ts, "text": h.body });
            if stable {
                v["cursor"] = h.cursor.to_string().into();
            }
            if let Some(n) = name {
                v["senderName"] = n.into();
            }
            if let Some(a) = avatar {
                v["senderAvatar"] = a.into();
            }
            if let Some(e) = h.emotes.and_then(|e| serde_json::from_str::<Value>(&e).ok()) {
                v["emotes"] = e;
            }
            v
        })
        .collect();
    if paged {
        Ok(json!({ "hits": hits, "pending": !stable, "more": more }))
    } else {
        Ok(Value::Array(hits))
    }
}
