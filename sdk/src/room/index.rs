//! The account's materialized chat list. Changes depend on the room itself and on
//! membership of its replacement. Keep the inverse edges even for hidden rooms.
use super::{Summary, listed, summary};
use crate::client::Client;
use crate::model::Membership;
use std::cmp::Reverse;
use std::collections::{BTreeSet, HashMap, HashSet};
use std::rc::Rc;

type Rank = Reverse<(u64, u64)>;

#[derive(Default)]
pub struct Index {
    pub order: Vec<Rc<Summary>>,
    ranks: HashMap<String, Rank>,
    predecessors: HashMap<String, HashSet<String>>,
    successors: HashMap<String, String>,
    spaces: HashSet<String>,
    made: bool,
}

impl Index {
    fn dependencies(&mut self, id: &str, successor: Option<String>) {
        if self.successors.get(id) == successor.as_ref() {
            return;
        }
        if let Some(old) = self.successors.remove(id)
            && let Some(ids) = self.predecessors.get_mut(&old)
        {
            ids.remove(id);
            if ids.is_empty() {
                self.predecessors.remove(&old);
            }
        }
        if let Some(next) = successor {
            self.predecessors
                .entry(next.clone())
                .or_default()
                .insert(id.to_owned());
            self.successors.insert(id.to_owned(), next);
        }
    }

    fn position(&self, rank: Rank, id: &str) -> usize {
        self.order
            .partition_point(|row| (self.ranks[&row.id], row.id.as_str()) < (rank, id))
    }

    /// Brings these rooms' rows up to date and in their place. Answers whether the spaces changed.
    fn refresh(&mut self, c: &Client, changed: &BTreeSet<String>) -> bool {
        let first = !std::mem::replace(&mut self.made, true);
        let mut spaces = first;
        let mut rooms = c.rooms.borrow_mut();
        let mut affected = changed.clone();
        if first {
            affected.extend(rooms.keys().cloned());
        } else {
            for id in changed {
                if let Some(ids) = self.predecessors.get(id) {
                    affected.extend(ids.iter().cloned());
                }
            }
        }
        let rebuild = first || affected.len() > 16;
        for id in affected {
            let room = rooms.get(&id);
            let successor = room.and_then(|r| r.rec.state_str("m.room.tombstone", "", "replacement_room"));
            self.dependencies(&id, successor);
            if room.is_some_and(|r| r.rec.membership == Membership::Joined && r.rec.is_space()) {
                self.spaces.insert(id.clone());
                spaces = true;
            } else {
                spaces |= self.spaces.remove(&id);
            }
            let old = self.ranks.get(&id).copied();
            let visible = room.filter(|r| listed(r, &rooms));
            let rank = visible.map(|r| Reverse((c.sends.borrow().newest_ts(&id).max(r.rec.activity), r.rec.bump_stamp)));
            let row = visible.map(|r| {
                let next = summary(c, r);
                match &r.rec.summary {
                    Some(s) if **s == next => (s.clone(), false),
                    _ => (Rc::new(next), true),
                }
            });
            if let Some((row, true)) = &row
                && let Some(r) = rooms.get_mut(&id)
            {
                r.rec.summary = Some(row.clone());
                r.dirty = true;
            }
            if rebuild {
                match rank {
                    Some(v) => self.ranks.insert(id, v),
                    None => self.ranks.remove(&id),
                };
                continue;
            }
            if let Some(r) = old {
                let at = self.position(r, &id);
                if old == rank {
                    self.order[at] = row.expect("a room with a rank is shown").0;
                    continue;
                }
                self.order.remove(at);
                self.ranks.remove(&id);
            }
            if let (Some(r), Some((row, _))) = (rank, row) {
                let at = self.position(r, &id);
                self.order.insert(at, row);
                self.ranks.insert(id, r);
            }
        }
        if rebuild {
            let mut order: Vec<Rc<Summary>> = self.ranks.keys().filter_map(|id| rooms.get(id)?.rec.summary.clone()).collect();
            order.sort_unstable_by(|a, b| self.ranks[&a.id].cmp(&self.ranks[&b.id]).then_with(|| a.id.cmp(&b.id)));
            self.order = order;
        }
        spaces
    }
}

pub fn refresh_list(c: &Client, changed: &BTreeSet<String>) {
    let spaces = c.list.borrow_mut().refresh(c, changed);
    c.feeds.wake("rooms");
    if spaces {
        c.feeds.wake("spaces");
    }
}
