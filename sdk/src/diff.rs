//! Ops that turn one list into another, for the UI's lists (`ListOp` in protocol.ts).
//!
//! Lists change at their ends (new messages, older pages) or in place (an edit, a reaction), so
//! the ops are: what changed in the common prefix and suffix as `set`s, and the middle replaced.
//! A change that's most of the list is a `reset`. Items are kept as JSON text: comparing them
//! tells a change, and the ops are written straight out without parsing anything again.

use std::fmt::Write;

/// An item of a list: its stable id and its JSON.
#[derive(Clone)]
pub struct Item {
    pub id: String,
    pub json: String,
}

fn values(items: &[Item]) -> String {
    let mut s = String::with_capacity(items.iter().map(|i| i.json.len() + 1).sum::<usize>() + 2);
    s.push('[');
    for (k, i) in items.iter().enumerate() {
        if k > 0 {
            s.push(',');
        }
        s.push_str(&i.json);
    }
    s.push(']');
    s
}

pub fn snapshot(items: &[Item]) -> String {
    values(items)
}

/// The ops, as a JSON array; `None` when nothing changed.
pub fn ops(old: &[Item], new: &[Item]) -> Option<String> {
    let mut out: Vec<String> = Vec::new();
    let mut pre = 0;
    while pre < old.len() && pre < new.len() && old[pre].id == new[pre].id {
        pre += 1;
    }
    let mut suf = 0;
    while suf < old.len() - pre && suf < new.len() - pre && old[old.len() - 1 - suf].id == new[new.len() - 1 - suf].id {
        suf += 1;
    }
    let removed = old.len() - pre - suf;
    let inserted = new.len() - pre - suf;
    if removed > 0 && inserted > 0 && removed + inserted > 16 && removed + inserted > new.len() {
        return Some(format!(r#"[{{"op":"reset","values":{}}}]"#, values(new)));
    }
    for i in 0..pre {
        if old[i].json != new[i].json {
            out.push(format!(r#"{{"op":"set","index":{i},"value":{}}}"#, new[i].json));
        }
    }
    if suf == 0 && removed > 1 {
        out.push(format!(r#"{{"op":"truncate","length":{pre}}}"#));
    } else {
        for k in (0..removed).rev() {
            out.push(format!(r#"{{"op":"remove","index":{}}}"#, pre + k));
        }
    }
    if inserted > 0 {
        if suf == 0 {
            out.push(format!(r#"{{"op":"append","values":{}}}"#, values(&new[pre..pre + inserted])));
        } else {
            for k in 0..inserted {
                out.push(format!(r#"{{"op":"insert","index":{},"value":{}}}"#, pre + k, new[pre + k].json));
            }
        }
    }
    for k in 0..suf {
        let (o, n) = (&old[old.len() - suf + k], &new[new.len() - suf + k]);
        if o.json != n.json {
            out.push(format!(r#"{{"op":"set","index":{},"value":{}}}"#, new.len() - suf + k, n.json));
        }
    }
    if out.is_empty() {
        return None;
    }
    let mut s = String::from("[");
    for (k, o) in out.iter().enumerate() {
        if k > 0 {
            s.push(',');
        }
        let _ = s.write_str(o);
    }
    s.push(']');
    Some(s)
}
