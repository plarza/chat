//! What a message says: its Markdown, as Matrix content.
//!
//! GitHub's Markdown with every line break kept, bare links linked, and custom emoji drawn as
//! images. A message whose Markdown says nothing plain text doesn't goes without HTML.

use pulldown_cmark::{CowStr, Event, Options, Parser, Tag, TagEnd, html};
use serde_json::{Map, Value, json};

fn escape(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    for c in s.chars() {
        match c {
            '&' => out.push_str("&amp;"),
            '<' => out.push_str("&lt;"),
            '>' => out.push_str("&gt;"),
            '"' => out.push_str("&quot;"),
            _ => out.push(c),
        }
    }
    out
}

/// Where a bare link in `s` ends: at whitespace or `<`, less punctuation that ends a sentence and
/// a closing bracket it didn't open.
fn link_end(s: &str) -> usize {
    let mut end = s.find(|c: char| c.is_whitespace() || c == '<').unwrap_or(s.len());
    loop {
        let t = &s[..end];
        let Some(last) = t.chars().last() else { return 0 };
        let opens = t.matches('(').count();
        let closes = t.matches(')').count();
        if matches!(last, '.' | ',' | ':' | ';' | '!' | '?' | '"' | '\'' | '*' | '_' | '~') || (last == ')' && closes > opens) {
            end -= last.len_utf8();
        } else {
            return end;
        }
    }
}

/// Text with its bare links (`https://…`, `http://…`, `www.…`) made links.
fn autolink<'a>(text: CowStr<'a>, out: &mut Vec<Event<'a>>) {
    let s = text.as_ref();
    let mut rest = 0;
    let mut i = 0;
    while i < s.len() {
        let at = &s[i..];
        let starts = at.starts_with("https://") || at.starts_with("http://") || at.starts_with("www.");
        let boundary = i == 0 || s[..i].chars().last().is_some_and(|c| c.is_whitespace() || "(<*_~".contains(c));
        if starts && boundary {
            let end = link_end(at);
            let scheme = if at.starts_with("www.") { 4 } else { at.find("://").map(|p| p + 3).unwrap_or(0) };
            let ok = if at.starts_with("www.") { at.get(4..end).is_some_and(|s| s.contains('.')) } else { end > scheme };
            if ok {
                if rest < i {
                    out.push(Event::Text(CowStr::from(s[rest..i].to_owned())));
                }
                let shown = &at[..end];
                let href = if shown.starts_with("www.") { format!("http://{shown}") } else { shown.to_owned() };
                out.push(Event::Start(Tag::Link { link_type: pulldown_cmark::LinkType::Autolink, dest_url: href.into(), title: "".into(), id: "".into() }));
                out.push(Event::Text(CowStr::from(shown.to_owned())));
                out.push(Event::End(TagEnd::Link));
                i += end;
                rest = i;
                continue;
            }
        }
        i += at.chars().next().map(char::len_utf8).unwrap_or(1);
    }
    if rest == 0 {
        out.push(Event::Text(text));
    } else if rest < s.len() {
        out.push(Event::Text(CowStr::from(s[rest..].to_owned())));
    }
}

/// Markdown to HTML, a single paragraph without its `<p>`.
pub(crate) fn render(body: &str) -> String {
    let opts = Options::ENABLE_TABLES | Options::ENABLE_STRIKETHROUGH | Options::ENABLE_TASKLISTS | Options::ENABLE_GFM;
    let mut events = Vec::new();
    let mut in_link = 0;
    for e in Parser::new_ext(body, opts) {
        match e {
            Event::SoftBreak => events.push(Event::HardBreak),
            Event::Start(Tag::Link { .. }) => {
                in_link += 1;
                events.push(e);
            }
            Event::End(TagEnd::Link) => {
                in_link -= 1;
                events.push(e);
            }
            Event::Text(t) if in_link == 0 => autolink(t, &mut events),
            e => events.push(e),
        }
    }
    let mut out = String::with_capacity(body.len() * 2);
    html::push_html(&mut out, events.into_iter());
    let out = out.replace("<br />\n", "<br>").replace("<br />", "<br>");
    let out = out.trim();
    match out.strip_prefix("<p>").and_then(|s| s.strip_suffix("</p>")) {
        Some(inner) if !inner.contains("<p>") => inner.to_owned(),
        _ => out.to_owned(),
    }
}

/// The custom emoji's stand-ins: characters of no use in a message, so Markdown leaves them be.
const BASE: u32 = 0xF0000;

fn stand_in(i: usize) -> char {
    char::from_u32(BASE + i as u32).unwrap_or('\u{FFFD}')
}

fn which(c: char) -> Option<usize> {
    let n = c as u32;
    (BASE..BASE + 0xFFFE).contains(&n).then(|| (n - BASE) as usize)
}

/// `s` with each stand-in made `f(its shortcode)`.
fn each(s: &str, used: &[String], f: impl Fn(&str) -> String) -> String {
    let mut out = String::with_capacity(s.len());
    for c in s.chars() {
        match which(c).and_then(|i| used.get(i)) {
            Some(code) => out.push_str(&f(code)),
            None => out.push(c),
        }
    }
    out
}

/// Inside a tag (a link's address, percent-encoded) and in code, a stand-in is what was typed.
fn typed_back(html: &str, used: &[String]) -> String {
    let back = |s: &str| each(&decode_stand_ins(s), used, |c| format!(":{c}:"));
    let mut out = String::with_capacity(html.len());
    let mut i = 0;
    while i < html.len() {
        let rest = &html[i..];
        if rest.starts_with("<code") {
            let end = rest.find("</code>").map(|e| e + "</code>".len()).unwrap_or(rest.len());
            out.push_str(&back(&rest[..end]));
            i += end;
        } else if rest.starts_with('<') {
            let end = rest.find('>').map(|e| e + 1).unwrap_or(rest.len());
            out.push_str(&back(&rest[..end]));
            i += end;
        } else {
            let end = rest.find('<').unwrap_or(rest.len());
            out.push_str(&rest[..end]);
            i += end;
        }
    }
    out
}

/// A stand-in percent-encoded in a URL (`%F3%B0%80%80`), decoded.
fn decode_stand_ins(s: &str) -> String {
    let b = s.as_bytes();
    let mut out = String::with_capacity(s.len());
    let mut i = 0;
    while i < b.len() {
        if b[i] == b'%' && i + 12 <= b.len() && s[i..].starts_with("%F3%B") {
            let hex = |at: usize| u8::from_str_radix(&s[at..at + 2], 16).ok();
            let bytes = [hex(i + 1), hex(i + 4), hex(i + 7), hex(i + 10)];
            if s.as_bytes()[i + 3] == b'%' && s.as_bytes()[i + 6] == b'%' && s.as_bytes()[i + 9] == b'%'
                && let [Some(a), Some(b2), Some(c), Some(d)] = bytes
                && let Ok(ch) = std::str::from_utf8(&[a, b2, c, d])
                && ch.chars().next().and_then(which).is_some()
            {
                out.push_str(ch);
                i += 12;
                continue;
            }
        }
        let ch = s[i..].chars().next().unwrap_or('\u{FFFD}');
        out.push(ch);
        i += ch.len_utf8();
    }
    out
}

/// Markdown to HTML with custom emoji as inline images; none when no emoji is used.
fn with_emotes(body: &str, emotes: &Map<String, Value>) -> Option<String> {
    let mut used: Vec<String> = Vec::new();
    let mut md = String::with_capacity(body.len());
    let mut rest = body;
    while let Some(start) = rest.find(':') {
        md.push_str(&rest[..start]);
        let after = &rest[start + 1..];
        let len = after.find(|c: char| !(c.is_ascii_alphanumeric() || c == '_' || c == '-')).unwrap_or(after.len());
        let code = &after[..len];
        if len > 0 && after[len..].starts_with(':') && emotes.get(code).and_then(Value::as_str).is_some() {
            md.push(stand_in(used.len()));
            used.push(code.to_owned());
            rest = &after[len + 1..];
        } else {
            md.push(':');
            rest = after;
        }
    }
    md.push_str(rest);
    if used.is_empty() {
        return None;
    }
    let html = typed_back(&render(&md), &used);
    Some(each(&html, &used, |c| {
        let src = emotes.get(c).and_then(Value::as_str).unwrap_or_default();
        format!("<img data-mx-emoticon src=\"{}\" alt=\":{}:\" title=\":{}:\" height=\"32\" />", escape(src), escape(c), escape(c))
    }))
}

/// A message's HTML: none when it's sent as it is, or when the Markdown changes nothing.
pub fn html(body: &str, plain: bool, emotes: Option<&Map<String, Value>>) -> Option<String> {
    if plain {
        return None;
    }
    if let Some(h) = emotes.and_then(|e| with_emotes(body, e)) {
        return Some(h);
    }
    let h = render(body);
    (h != escape(body).replace('\n', "<br>")).then_some(h)
}

/// `{ userIds, room }` as Matrix's `m.mentions`.
pub fn mentions(m: Option<&Value>) -> Value {
    let Some(m) = m.filter(|m| m.is_object()) else { return json!({}) };
    let mut out = json!({ "user_ids": m.get("userIds").cloned().unwrap_or_else(|| json!([])) });
    if m.get("room").and_then(Value::as_bool).unwrap_or(false) {
        out["room"] = true.into();
    }
    out
}

/// A message's content: `kind` text, notice or emote; its Markdown as HTML (unless `plain`); its
/// mentions; custom emoji by shortcode.
pub fn content(body: &str, kind: Option<&str>, mention: Option<&Value>, plain: bool, emotes: Option<&Map<String, Value>>) -> Value {
    let msgtype = match kind {
        Some("emote") => "m.emote",
        Some("notice") => "m.notice",
        _ => "m.text",
    };
    let mut c = json!({ "msgtype": msgtype, "body": body });
    if let Some(h) = html(body, plain, emotes) {
        c["format"] = "org.matrix.custom.html".into();
        c["formatted_body"] = h.into();
    }
    // `null`: no list at all, so servers find mentions by name in the text (the iPhone's composer
    // picks no one). Absent: an empty list, as the web's composer says when it picked no one.
    if mention.is_none_or(|m| !m.is_null()) {
        c["m.mentions"] = mentions(mention);
    }
    c
}

/// The content an `OutgoingMessage` (protocol.ts) describes.
pub fn of_message(a: &Value) -> Value {
    content(
        a["body"].as_str().unwrap_or_default(),
        a["kind"].as_str(),
        a.get("mentions"),
        a["plain"].as_bool().unwrap_or(false),
        a.get("emotes").and_then(Value::as_object),
    )
}
