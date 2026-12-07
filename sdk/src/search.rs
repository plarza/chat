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
    s.nfd().filter(|c| !unicode_normalization::char::is_combining_mark(*c)).collect::<String>().to_lowercase()
}

/// The words someone searched for, as the index compares them.
pub fn words(term: &str) -> Vec<String> {
    fold(term).split_whitespace().map(str::to_owned).collect()
}

/// What a message says, to search: its body, a caption, a poll's question.
fn text(ev: &Event) -> Option<String> {
    let c = &ev.content;
    let text = match ev.kind.as_str() {
        "m.room.message" => {
            let body = c["body"].as_str()?;
            match c["msgtype"].as_str() {
                // A file's body is its name, unless it has a caption.
                Some("m.image") | Some("m.video") | Some("m.audio") | Some("m.file") => {
                    let f = c["filename"].as_str();
                    if f.is_some_and(|f| f != body) { body } else { return None }
                }
                _ => body,
            }
        }
        "m.poll.start" | "org.matrix.msc3381.poll.start" => {
            let p = c.get("m.poll").or_else(|| c.get("org.matrix.msc3381.poll.start"))?;
            p["question"]["m.text"][0]["body"].as_str().or(p["question"]["org.matrix.msc1767.text"].as_str()).or(p["question"]["body"].as_str())?
        }
        _ => return None,
    };
    let text = text.trim();
    (!text.is_empty()).then(|| text.to_owned())
}

/// What storing this event does to the search index.
pub fn text_of(rec: &EvRecord, ev: &Event) -> Option<Text> {
    if ev.event_id.is_empty() {
        return None;
    }
    if ev.kind == "m.room.redaction" {
        let target = ev.content["redacts"].as_str().or_else(|| ev.unsigned.get("redacts").and_then(Value::as_str));
        let target = target.map(str::to_owned).or_else(|| serde_json::from_str::<Value>(&rec.raw).ok()?["redacts"].as_str().map(str::to_owned))?;
        return Some(Text::Remove { id: target });
    }
    if ev.redacted {
        return Some(Text::Remove { id: ev.event_id.clone() });
    }
    if let Some(("m.replace", target)) = ev.relates_to() {
        let nc = ev.content.get("m.new_content")?;
        let body = nc["body"].as_str()?.trim();
        return (!body.is_empty()).then(|| Text::Edit { target: target.to_owned(), ts: ev.ts, body: body.to_owned() });
    }
    let body = text(ev)?;
    let c = &ev.content;
    let emotes = (c["format"] == "org.matrix.custom.html")
        .then(|| c["formatted_body"].as_str().filter(|h| h.contains("data-mx-emoticon")).and_then(emotes_in))
        .flatten()
        .map(|e| e.to_string());
    Some(Text::Put { sender: ev.sender.clone(), ts: ev.ts, body, emotes })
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

/// Messages with every word of `term`, newest first: in one chat or all, older than `before`
/// (ms) for the next page. What's stored answers at once; with nothing there, it waits for the
/// history still to be read (that chat's first) until some turns up, so none means there are
/// no more.
pub async fn search_messages(c: &Client, term: &str, room: Option<&str>, before: Option<u64>, limit: usize) -> Result<Value> {
    let words = words(term);
    if words.is_empty() {
        return Ok(json!([]));
    }
    if let Some(r) = room {
        crate::history::first(c, r);
    }
    let ignored = c.derived().ignored.clone();
    let mut before = before;
    let found = loop {
        // Ignored people's messages are left out after the query: asked for a little more.
        let found = c.store.search(words.clone(), room.map(str::to_owned), before, (limit + ignored.len().min(limit)) as u32).await?;
        let oldest = found.iter().map(|h| h.ts).min();
        let found: Vec<_> = found.into_iter().filter(|h| !ignored.contains(&h.sender)).collect();
        if !found.is_empty() {
            break found;
        }
        match oldest {
            // Only ignored people's: on past them.
            Some(ts) => before = Some(ts),
            None if crate::history::more(c, room).await => {}
            None => break found,
        }
    };
    let hits: Vec<Value> = found
        .into_iter()
        .take(limit)
        .map(|h| {
            let (name, avatar) = c.with_room(&h.room, |r| {
                let (n, a, _) = timeline::profile(&r.rec, &h.sender);
                (n, a)
            }).unwrap_or((None, None));
            let mut v = json!({ "roomId": h.room, "eventId": h.id, "senderId": h.sender, "ts": h.ts, "text": h.body });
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
    Ok(Value::Array(hits))
}
