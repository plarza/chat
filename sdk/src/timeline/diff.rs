//! Ops that turn one list into another, for the UI's lists (`ListOp` in protocol.ts).
//! Unchanged rows share their encoded JSON with the memo and the previous snapshot.

use std::rc::Rc;

#[derive(Clone)]
pub struct Row {
    pub id: String,
    pub json: String,
}

pub type Item = Rc<Row>;

pub fn item(id: String, json: String) -> Item {
    Rc::new(Row { id, json })
}

pub fn snapshot(items: &[Item]) -> String {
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

/// A full timeline advances at both ends. Likewise, one room jumping to the top
/// shifts the intervening rooms by one. Keep the shared run even if some rows changed.
fn overlap(a: &[Item], b: &[Item]) -> Option<usize> {
    let first = b.first()?;
    let min = a.len().max(b.len()).div_ceil(2);
    let offset = a.iter().position(|row| row.id == first.id)?;
    let rest = &a[offset..];
    (rest.len() >= min && rest.len() <= b.len() && rest.iter().zip(b).all(|(x, y)| x.id == y.id))
        .then_some(rest.len())
}

fn sets(out: &mut Vec<String>, at: usize, old: &[Item], new: &[Item]) {
    for (k, (o, n)) in old.iter().zip(new).enumerate() {
        if !Rc::ptr_eq(o, n) && o.json != n.json {
            out.push(format!(r#"{{"op":"set","index":{},"value":{}}}"#, at + k, n.json));
        }
    }
}

fn splice(out: &mut Vec<String>, at: usize, remove: usize, insert: &[Item], end: bool) {
    if end && remove > 1 {
        out.push(format!(r#"{{"op":"truncate","length":{at}}}"#));
    } else {
        for k in (0..remove).rev() {
            out.push(format!(r#"{{"op":"remove","index":{}}}"#, at + k));
        }
    }
    if end && !insert.is_empty() {
        out.push(format!(r#"{{"op":"append","values":{}}}"#, snapshot(insert)));
    } else {
        for (k, item) in insert.iter().enumerate() {
            out.push(format!(r#"{{"op":"insert","index":{},"value":{}}}"#, at + k, item.json));
        }
    }
}

/// The ops, as a JSON array; `None` when nothing changed.
pub fn ops(old: &[Item], new: &[Item]) -> Option<String> {
    let pre = old.iter().zip(new).take_while(|(o, n)| o.id == n.id).count();
    let suf = old[pre..].iter().rev().zip(new[pre..].iter().rev()).take_while(|(o, n)| o.id == n.id).count();
    let a = &old[pre..old.len() - suf];
    let b = &new[pre..new.len() - suf];
    let mut out = Vec::new();
    if let Some(n) = overlap(a, b) {
        splice(&mut out, pre, a.len() - n, &[], false);
        sets(&mut out, pre, &a[a.len() - n..], &b[..n]);
        splice(&mut out, pre + n, 0, &b[n..], suf == 0);
    } else if let Some(n) = overlap(b, a) {
        splice(&mut out, pre + n, a.len() - n, &[], suf == 0);
        sets(&mut out, pre, &a[..n], &b[b.len() - n..]);
        splice(&mut out, pre, 0, &b[..b.len() - n], false);
    } else {
        let changed = a.len() + b.len();
        if !a.is_empty() && !b.is_empty() && changed > 16 && changed > new.len() {
            return Some(format!(r#"[{{"op":"reset","values":{}}}]"#, snapshot(new)));
        }
        splice(&mut out, pre, a.len(), b, suf == 0);
    }
    sets(&mut out, 0, &old[..pre], &new[..pre]);
    sets(&mut out, new.len() - suf, &old[old.len() - suf..], &new[new.len() - suf..]);
    (!out.is_empty()).then(|| format!("[{}]", out.join(",")))
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::{Value, json};

    fn rows(ids: impl Iterator<Item = usize>) -> Vec<Item> {
        ids.map(|id| item(id.to_string(), id.to_string())).collect()
    }

    fn check(old: &[Item], new: &[Item], max_ops: usize) {
        let mut list: Vec<Value> = serde_json::from_str(&snapshot(old)).unwrap();
        let ops: Vec<Value> = serde_json::from_str(&ops(old, new).unwrap_or("[]".into())).unwrap();
        assert!(ops.len() <= max_ops);
        for op in ops {
            let index = op["index"].as_u64().unwrap_or_default() as usize;
            match op["op"].as_str().unwrap() {
                "append" => list.extend(op["values"].as_array().unwrap().iter().cloned()),
                "insert" => list.insert(index, op["value"].clone()),
                "remove" => { list.remove(index); }
                "set" => list[index] = op["value"].clone(),
                "truncate" => list.truncate(op["length"].as_u64().unwrap() as usize),
                _ => panic!("unexpected op: {op}"),
            }
        }
        assert_eq!(json!(list).to_string(), snapshot(new));
    }

    #[test]
    fn sliding_window_preserves_day_and_overlapping_messages() {
        let old = rows(0..41);
        let mut new = rows([0].into_iter().chain(2..42));
        check(&old, &new, 2);
        new[7] = item(new[7].id.clone(), "1234".into());
        check(&old, &new, 3);
        check(&new, &old, 3);
    }

    #[test]
    fn room_moves_preserve_the_middle_and_changes_at_both_ends() {
        let old = rows(0..200);
        let mut new = old.clone();
        new[2..180].rotate_right(1);
        new[0] = item("0".into(), "-1".into());
        new[199] = item("199".into(), "-2".into());
        check(&old, &new, 4);
        check(&new, &old, 4);
        check(&old, &old, 0);
    }
}
