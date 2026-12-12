//! The account's materialized chat list. Changes depend on the room itself and on
//! membership of its replacement. Keep the inverse edges even for hidden rooms.
use super::{listed, summary};
use crate::client::Client;
use crate::model::Membership;
use crate::timeline::diff::{self, Item};
use std::cmp::Reverse;
use std::collections::{BTreeSet, HashMap, HashSet};

type Rank = Reverse<(u64, u64)>;

#[derive(Default)]
pub struct Index {
    pub order: Vec<Item>,
    ranks: HashMap<String, Rank>,
    predecessors: HashMap<String, HashSet<String>>,
    successors: HashMap<String, String>,
    spaces: HashSet<String>,
    loaded: Option<bool>,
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

    fn refresh(&mut self, c: &Client, changed: &BTreeSet<String>) -> (Option<String>, bool) {
        let loaded = c.list_loaded.get();
        let previous = self.loaded.replace(loaded);
        let first = previous.is_none();
        let mut spaces_changed = first;
        let mut summaries = Vec::new();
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
        let mut moves = Vec::new();
        for id in affected {
            let room = rooms.get(&id);
            let successor =
                room.and_then(|r| r.rec.state_str("m.room.tombstone", "", "replacement_room"));
            self.dependencies(&id, successor);
            if room.is_some_and(|r| r.rec.membership == Membership::Joined && r.rec.is_space()) {
                self.spaces.insert(id.clone());
                spaces_changed = true;
            } else {
                spaces_changed |= self.spaces.remove(&id);
            }
            let old = self.ranks.get(&id).copied();
            let visible = room.filter(|r| listed(r, &rooms));
            let rank = visible.map(|r| {
                Reverse((
                    c.sends.borrow().newest_ts(&id).max(r.rec.activity),
                    r.rec.bump_stamp,
                ))
            });
            if let Some(r) = visible {
                let next = summary(c, r);
                let different = r.rec.summary.as_ref() != Some(&next);
                if old.is_none() || different {
                    summaries.push(next.to_string());
                }
                if different {
                    let r = rooms.get_mut(&id).unwrap();
                    r.rec.summary = Some(next);
                    r.dirty = true;
                }
            }
            if old == rank {
                continue;
            }
            if rebuild {
                match rank {
                    Some(v) => self.ranks.insert(id, v),
                    None => self.ranks.remove(&id),
                };
                continue;
            }
            // A move is expressed in the coordinate system after earlier moves.
            let from = old.map(|r| self.position(r, &id));
            let row = from.map(|at| self.order.remove(at));
            self.ranks.remove(&id);
            let to = rank.map(|r| {
                let at = self.position(r, &id);
                self.order.insert(at, row.unwrap_or_else(|| entry(&id)));
                self.ranks.insert(id.clone(), r);
                at
            });
            if from == to {
                continue;
            }
            if let Some(index) = from {
                moves.push(format!(r#"{{"op":"remove","index":{index}}}"#));
            }
            if let Some(index) = to {
                moves.push(format!(
                    r#"{{"op":"insert","index":{index},"value":{}}}"#,
                    self.order[index].json
                ));
            }
        }
        let ops = if rebuild {
            let mut next: Vec<_> = self.ranks.keys().map(|id| entry(id)).collect();
            next.sort_unstable_by(|a, b| {
                self.ranks[&a.id]
                    .cmp(&self.ranks[&b.id])
                    .then_with(|| a.id.cmp(&b.id))
            });
            let old = std::mem::replace(&mut self.order, next);
            if first {
                None
            } else {
                diff::ops(&old, &self.order)
            }
        } else {
            (!moves.is_empty()).then(|| format!("[{}]", moves.join(",")))
        };
        if previous == Some(loaded) && ops.is_none() && summaries.is_empty() {
            return (None, spaces_changed);
        }
        let rooms = summaries.join(",");
        let payload = if first {
            format!(
                r#"{{"kind":"snapshot","order":{},"rooms":[{rooms}],"loaded":{loaded}}}"#,
                diff::snapshot(&self.order)
            )
        } else {
            format!(
                r#"{{"kind":"delta","ops":{},"rooms":[{rooms}],"loaded":{loaded}}}"#,
                ops.as_deref().unwrap_or("[]")
            )
        };
        (Some(payload), spaces_changed)
    }
}

fn entry(id: &str) -> Item {
    diff::item(id.to_owned(), serde_json::to_string(id).unwrap())
}

pub fn refresh_list(c: &Client, changed: &BTreeSet<String>) {
    let (payload, spaces) = c.list.borrow_mut().refresh(c, changed);
    if let Some(payload) = payload {
        c.emit("rooms", "delta", &payload);
    }
    if spaces {
        super::spaces::refresh(c);
    }
}
