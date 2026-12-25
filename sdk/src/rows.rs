//! What the screens are given: lists of typed rows, handed over in aza-store's format, one buffer
//! read in place by Swift and JavaScript. A cell is decoded when it's asked for.
//!
//! An update is aza-store's `Update`: edits to the list shown, then the rows that are new or
//! changed. View 0 is the list. View 1, where there is one, is a single row about the list as a
//! whole. A short list inside a row (its reactions) is a buffer of the same format in a cell.
//!
//! The columns are named once more in `src/lib/client/rows.ts` and `ios/Shared/Rows.swift`.

use std::rc::Rc;

use aza_store::{Change, Edit, RowsBuilder, Update};

/// Cells of one row after the other.
pub struct Cells {
    rows: RowsBuilder,
    js: bool,
}

impl Cells {
    pub fn new(columns: usize, js: bool) -> Cells {
        Cells { rows: RowsBuilder::new(columns), js }
    }
    pub fn text(&mut self, s: &str) {
        self.rows.push(s);
    }
    pub fn some(&mut self, s: Option<&str>) {
        self.rows.push(s.map_or(aza_store::Value::Null, aza_store::Value::Text));
    }
    pub fn int(&mut self, n: i64) {
        self.rows.push(n);
    }
    /// Counts, sizes and times are far from where this would matter.
    pub fn number(&mut self, n: Option<u64>) {
        self.rows.push(n.map_or(aza_store::Value::Null, |n| aza_store::Value::Int(n as i64)));
    }
    /// A cell as the store has it.
    pub fn value(&mut self, v: aza_store::rusqlite::types::ValueRef<'_>) {
        use aza_store::rusqlite::types::ValueRef as V;
        use aza_store::Value;
        self.rows.push(match v {
            V::Null => Value::Null,
            V::Integer(n) => Value::Int(n),
            V::Real(n) => Value::Real(n),
            V::Text(t) => std::str::from_utf8(t).map_or(Value::Null, Value::Text),
            V::Blob(b) => Value::Blob(b),
        });
    }
    pub fn done(self) -> aza_store::Rows {
        self.rows.finish()
    }
    /// Short names without line breaks (IDs), together in one cell.
    pub fn names<'a>(&mut self, names: impl IntoIterator<Item = &'a String>) {
        let all: Vec<&str> = names.into_iter().map(String::as_str).collect();
        self.some((!all.is_empty()).then(|| all.join("\n")).as_deref());
    }
    /// A list within the row; nothing for an empty one.
    pub fn list<T: Shown>(&mut self, items: &[T]) {
        if items.is_empty() {
            return self.some(None);
        }
        let mut c = Cells::new(T::COLUMNS, self.js);
        items.iter().for_each(|i| i.put(&mut c));
        self.rows.push(&c.bytes()[..]);
    }
    pub fn one<T: Shown>(&mut self, item: Option<&T>) {
        self.list(item.map_or(&[][..], std::slice::from_ref));
    }
    fn bytes(self) -> Vec<u8> {
        let rows = self.rows.finish();
        if self.js { rows.for_js() } else { rows.into_bytes() }
    }
}

/// Something with a row of its own.
pub trait Shown {
    const COLUMNS: usize;
    fn put(&self, row: &mut Cells);
}

/// A row of a live list: which one it is, for as long as it's shown.
pub trait Listed: Shown + PartialEq {
    fn id(&self) -> &str;
}

/// The change that turns `old` into `new`, or nothing.
pub fn change<T: Listed>(old: &[Rc<T>], new: &[Rc<T>], js: bool) -> Option<Change> {
    let (edits, rows) = diff(old, new);
    if edits.is_empty() {
        return None;
    }
    let mut c = Cells::new(T::COLUMNS, js);
    rows.iter().for_each(|i| new[*i].put(&mut c));
    Some(Change { edits, rows: c.rows.finish(), ..Default::default() })
}

/// A list handed over once, whole.
pub fn whole<T: Shown>(items: &[T], js: bool) -> Change {
    let mut c = Cells::new(T::COLUMNS, js);
    items.iter().for_each(|i| i.put(&mut c));
    Change { edits: vec![Edit::Reset { row: 0, count: items.len() }], rows: c.rows.finish(), ..Default::default() }
}

/// About a list as a whole: its one row.
pub fn about(js: bool, columns: usize, put: impl FnOnce(&mut Cells)) -> Change {
    let mut c = Cells::new(columns, js);
    put(&mut c);
    Change { view: 1, edits: vec![Edit::Reset { row: 0, count: 1 }], rows: c.rows.finish(), ..Default::default() }
}

/// `first`: whatever was shown before this goes. An update says so as version 1.
pub fn encode(changes: Vec<Change>, first: bool, js: bool) -> Vec<u8> {
    Update { version: first.into(), changes }.encode(js)
}

/// The steps from one list to the next, and which rows of the new one they need. A list mostly
/// grows at an end, has a row change, or has one row move to the top: those take one step each.
fn diff<T: Listed>(old: &[Rc<T>], new: &[Rc<T>]) -> (Vec<Edit>, Vec<usize>) {
    let same = |a: &Rc<T>, b: &Rc<T>| Rc::ptr_eq(a, b) || a.id() == b.id();
    let before = old.iter().zip(new).take_while(|(a, b)| same(a, b)).count();
    let after = old[before..].iter().rev().zip(new[before..].iter().rev()).take_while(|(a, b)| same(a, b)).count();
    let (mut edits, mut rows) = (Vec::new(), Vec::new());
    let mut changed: Vec<usize> = Vec::new();
    let (a, b) = (&old[before..old.len() - after], &new[before..new.len() - after]);
    if !a.is_empty() || !b.is_empty() {
        let was: std::collections::HashMap<&str, &Rc<T>> = a.iter().map(|r| (r.id(), r)).collect();
        let is: std::collections::HashMap<&str, usize> = b.iter().enumerate().map(|(i, r)| (r.id(), i)).collect();
        if before + after == 0 && !b.iter().any(|r| was.contains_key(r.id())) {
            return (vec![Edit::Reset { row: 0, count: new.len() }], (0..new.len()).collect());
        }
        // What goes, from the end.
        let mut now: Vec<&str> = a.iter().map(|r| r.id()).collect();
        let mut end = now.len();
        while end > 0 {
            if is.contains_key(now[end - 1]) {
                end -= 1;
                continue;
            }
            let start = now[..end].iter().rposition(|id| is.contains_key(id)).map_or(0, |i| i + 1);
            edits.push(Edit::Remove { at: before + start, count: end - start });
            now.drain(start..end);
            end = start;
        }
        let mut i = 0;
        while i < b.len() {
            let id = b[i].id();
            if now.get(i) == Some(&id) {
                i += 1;
                continue;
            }
            if !was.contains_key(id) {
                let count = b[i..].iter().take_while(|r| !was.contains_key(r.id())).count();
                edits.push(Edit::Insert { at: before + i, row: rows.len(), count });
                rows.extend(before + i..before + i + count);
                now.splice(i..i, b[i..i + count].iter().map(|r| r.id()));
                i += count;
                continue;
            }
            // The row here belongs further on, or the one that belongs here comes from there.
            if now.get(i + 1) == Some(&id) {
                let gone = now.remove(i);
                let to = is[gone].min(now.len());
                now.insert(to, gone);
                edits.push(Edit::Move { from: before + i, to: before + to });
            } else {
                let from = i + now[i..].iter().position(|x| *x == id).expect("a row that stays");
                now.remove(from);
                now.insert(i, id);
                edits.push(Edit::Move { from: before + from, to: before + i });
            }
        }
        changed.extend(b.iter().enumerate().filter(|(_, r)| was.get(r.id()).is_some_and(|w| !Rc::ptr_eq(w, r) && ***w != ***r)).map(|(i, _)| before + i));
    }
    let ends = (0..before).map(|i| (i, i)).chain((0..after).rev().map(|i| (old.len() - 1 - i, new.len() - 1 - i)));
    changed.extend(ends.filter(|(o, n)| !Rc::ptr_eq(&old[*o], &new[*n]) && *old[*o] != *new[*n]).map(|(_, n)| n));
    for at in changed {
        edits.push(Edit::Update { at, row: rows.len() });
        rows.push(at);
    }
    (edits, rows)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[derive(PartialEq, Clone, Debug)]
    struct Line(String, i64);
    impl Shown for Line {
        const COLUMNS: usize = 2;
        fn put(&self, row: &mut Cells) {
            row.text(&self.0);
            row.int(self.1);
        }
    }
    impl Listed for Line {
        fn id(&self) -> &str {
            &self.0
        }
    }

    fn lines(ids: impl IntoIterator<Item = i64>) -> Vec<Rc<Line>> {
        ids.into_iter().map(|n| Rc::new(Line(n.to_string(), 0))).collect()
    }

    /// Applies a change as Swift and JavaScript do.
    fn check(old: &[Rc<Line>], new: &[Rc<Line>], most: usize) {
        let mut shown: Vec<Line> = old.iter().map(|r| (**r).clone()).collect();
        if let Some(c) = change(old, new, false) {
            assert!(c.edits.len() <= most, "{:?}", c.edits);
            let row = |i: usize| Line(c.rows.text(i, 0).to_owned(), c.rows.int(i, 1));
            for e in &c.edits {
                match *e {
                    Edit::Reset { row: r, count } => shown = (r..r + count).map(row).collect(),
                    Edit::Remove { at, count } => drop(shown.drain(at..at + count)),
                    Edit::Move { from, to } => {
                        let x = shown.remove(from);
                        shown.insert(to, x);
                    }
                    Edit::Insert { at, row: r, count } => drop(shown.splice(at..at, (r..r + count).map(row))),
                    Edit::Update { at, row: r } => shown[at] = row(r),
                }
            }
        }
        assert_eq!(shown, new.iter().map(|r| (**r).clone()).collect::<Vec<_>>());
    }

    #[test]
    fn common_changes_take_few_steps() {
        let old = lines(0..200);
        check(&old, &old, 0);
        check(&[], &old, 1);
        check(&old, &lines(0..204), 1);
        check(&old, &lines(-30..200), 1);
        // A window that moves on by one, and one with a day mark kept at its top.
        check(&old, &lines(1..201), 2);
        check(&old, &lines([0].into_iter().chain(2..202)), 2);
        // One chat to the top, one from the top down.
        let mut up = old.clone();
        up[0..150].rotate_right(1);
        check(&old, &up, 1);
        check(&up, &old, 1);
        let mut row = old.clone();
        row[70] = Rc::new(Line("70".into(), 9));
        check(&old, &row, 1);
        check(&old, &lines(500..600), 1);
        check(&old, &[], 1);
    }

    #[test]
    fn any_change_ends_in_the_new_list() {
        let mut seed = 7u64;
        let mut next = |n: u64| {
            seed = seed.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
            (seed >> 33) % n
        };
        let mut old = lines(0..24);
        for _ in 0..4096 {
            let mut new = old.clone();
            for _ in 0..next(6) {
                let at = next(new.len() as u64 + 1) as usize;
                match next(4) {
                    0 => new.insert(at, Rc::new(Line(format!("n{}", next(1 << 40)), 0))),
                    1 if at < new.len() => drop(new.remove(at)),
                    2 if at < new.len() => {
                        let x = new.remove(at);
                        new.insert(next(new.len() as u64 + 1) as usize, x);
                    }
                    3 if at < new.len() => new[at] = Rc::new(Line(new[at].0.clone(), next(99) as i64)),
                    _ => {}
                }
            }
            check(&old, &new, 64);
            old = new;
        }
    }
}
