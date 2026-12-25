//! A directory of durable room headers, with a bounded working set of decoded
//! timelines. Only rooms with mutable access since the last flush need inspection.
use crate::client::{Inner, RoomState, TAIL};
use crate::error::{Error, Result};
use crate::model::{Ev, Event};
use crate::store::Batch;
use std::collections::{HashMap, HashSet, VecDeque};
use std::ops::Deref;
use std::rc::{Rc, Weak};

const WARM_ROOMS: usize = 8;

#[derive(Default)]
pub struct Directory {
    data: HashMap<String, RoomState>,
    candidates: HashSet<String>,
    revision: u64,
    warm: VecDeque<String>,
}

impl Deref for Directory {
    type Target = HashMap<String, RoomState>;
    fn deref(&self) -> &Self::Target {
        &self.data
    }
}

impl FromIterator<(String, RoomState)> for Directory {
    fn from_iter<T: IntoIterator<Item = (String, RoomState)>>(items: T) -> Self {
        Self {
            data: items.into_iter().collect(),
            ..Default::default()
        }
    }
}

/// A commit remembers exactly which prefix of the journal SQLite received.
/// Cancellation leaves the original journal intact. Concurrent saves can
/// acknowledge overlapping prefixes in either order without losing edits.
struct Through {
    id: String,
    revision: u64,
    last: Option<Ev>,
}

impl Directory {
    pub fn insert(&mut self, id: String, mut room: RoomState) {
        self.revision += 1;
        room.write_revision = self.revision;
        self.candidates.insert(id.clone());
        self.data.insert(id, room);
    }

    pub fn remove(&mut self, id: &str) {
        self.warm.retain(|s| s != id);
        self.candidates.remove(id);
        self.data.remove(id);
    }

    pub fn get_mut(&mut self, id: &str) -> Option<&mut RoomState> {
        let r = self.data.get_mut(id)?;
        self.revision += 1;
        r.write_revision = self.revision;
        if !self.candidates.contains(id) {
            self.candidates.insert(id.to_owned());
        }
        Some(r)
    }

    fn prepare(&mut self, batch: &mut Batch) -> Result<Vec<Through>> {
        self.candidates.retain(|id| {
            self.data
                .get(id)
                .is_some_and(|r| r.dirty || !r.unsaved.is_empty())
        });
        let mut through = Vec::with_capacity(self.candidates.len());
        for id in &self.candidates {
            let r = &self.data[id];
            if r.dirty {
                batch.room(&r.rec)?;
            }
            for e in &r.unsaved {
                batch.parsed_event(id, e)?;
            }
            through.push(Through {
                id: id.clone(),
                revision: r.write_revision,
                last: r.unsaved.last().cloned(),
            });
        }
        Ok(through)
    }

    fn acknowledge(&mut self, through: Vec<Through>) -> Vec<String> {
        let mut released = Vec::new();
        for mark in through {
            let Some(r) = self.data.get_mut(&mark.id) else {
                continue;
            };
            if let Some(last) = mark.last
                && let Some(i) = r.unsaved.iter().rposition(|e| Rc::ptr_eq(e, &last))
            {
                r.unsaved.drain(..=i);
                if r.unsaved.capacity() > TAIL * 2 {
                    r.unsaved.shrink_to_fit();
                }
            }
            if r.write_revision == mark.revision {
                r.dirty = false;
                self.candidates.remove(&mark.id);
            }
            if r.unsaved.is_empty() && std::mem::take(&mut r.park_after_write) {
                released.push(mark.id);
            }
        }
        released
    }

    fn park(&mut self, id: &str, open: &HashSet<&str>) {
        let Some(room) = self.data.get_mut(id) else {
            return;
        };
        if room.events.is_none() || open.contains(id) || room.lease.strong_count() > 0 {
            return;
        }
        self.warm.retain(|s| s != id);
        room.trim(TAIL);
        if !room.unsaved.is_empty() {
            room.park_after_write = true;
            return;
        }
        self.warm.push_back(id.to_owned());
        while self.warm.len() > WARM_ROOMS {
            let victim = self.warm.pop_front().unwrap();
            let Some(r) = self.data.get_mut(&victim) else {
                continue;
            };
            if open.contains(victim.as_str()) || r.lease.strong_count() > 0 {
                continue;
            }
            if !r.unsaved.is_empty() {
                r.park_after_write = true;
                continue;
            }
            r.events = None;
            r.floor = i64::MAX;
            r.revision += 1;
        }
    }
}

/// A single pin shared by all in-flight readers of one incarnation of a room.
/// The last reader returns its window even on cancellation or an early error.
/// Open views keep their own pin through the subscription table.
pub struct Window {
    owner: Weak<Inner>,
    id: String,
}

impl Drop for Window {
    fn drop(&mut self) {
        if let Some(owner) = self.owner.upgrade() {
            owner.park([self.id.as_str()]);
        }
    }
}

impl Inner {
    pub async fn ensure_loaded(self: &Rc<Self>, id: &str) -> Result<Rc<Window>> {
        let (lease, empty) = {
            let mut rooms = self.rooms.borrow_mut();
            let room = rooms
                .data
                .get_mut(id)
                .ok_or_else(|| Error::invalid(format!("Unknown room {id}")))?;
            let lease = room.lease.upgrade().unwrap_or_else(|| {
                let pin = Rc::new(Window {
                    owner: Rc::downgrade(self),
                    id: id.to_owned(),
                });
                room.lease = Rc::downgrade(&pin);
                pin
            });
            if room.events.is_some() {
                return Ok(lease);
            }
            (lease, room.rec.chunks.is_empty())
        };
        crate::history::imported(self, id).await?;
        let rows = if empty {
            Vec::new()
        } else {
            self.store.events_before(id, i64::MAX, TAIL as u32).await?
        };
        let missing = self
            .with_room_mut(id, |r| {
                if r.lease.as_ptr() != Rc::as_ptr(&lease) {
                    return Err(Error::Cancelled);
                }
                if r.events.is_some() {
                    return Ok(Vec::new());
                }
                let floor = if rows.len() < TAIL {
                    i64::MIN
                } else {
                    rows[0].seq
                };
                let mut window: Vec<_> = rows
                    .into_iter()
                    .filter_map(Event::parse)
                    .map(Rc::new)
                    .collect();
                for e in r.pending().filter(|e| e.rec.seq >= floor) {
                    match window.binary_search_by_key(&e.rec.seq, |x| x.rec.seq) {
                        Ok(i) => window[i] = e.clone(),
                        Err(i) => window.insert(i, e.clone()),
                    }
                }
                let missing = window
                    .iter()
                    .filter(|e| e.rec.utd.is_some())
                    .map(|e| e.rec.seq)
                    .collect();
                r.floor = floor;
                r.events = Some(window);
                Ok(missing)
            })
            .ok_or(Error::Cancelled)??;
        if !missing.is_empty() {
            crate::crypto::retry_seqs(self, id, &missing).await;
        }
        Ok(lease)
    }

    pub async fn persist(&self, mut batch: Batch, durable: bool) -> Result<()> {
        // One after another: what the one before is still writing isn't saved yet as far as this
        // one knows, and would all be written again.
        let _turn = self.saving.lock().await;
        let through = self.rooms.borrow_mut().prepare(&mut batch)?;
        if !batch.is_empty() {
            self.store.commit(batch, durable).await?;
            self.pages.wake();
            let released = self.rooms.borrow_mut().acknowledge(through);
            if !released.is_empty() {
                self.park(released.iter().map(String::as_str));
            }
        }
        Ok(())
    }

    pub fn park<'a>(&self, ids: impl IntoIterator<Item = &'a str>) {
        let views = self.views.borrow();
        let open: HashSet<_> = views.values().map(|v| v.room.as_str()).collect();
        let mut rooms = self.rooms.borrow_mut();
        for id in ids {
            rooms.park(id, &open);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::model::{EvRecord, RoomRecord};
    fn write(d: &mut Directory, n: i64) {
        let r = d.get_mut("r").unwrap();
        r.place(vec![EvRecord{seq:n,raw:format!(r#"{{"type":"m.room.message","event_id":"${n}","sender":"@s:x","content":{{"body":"{n}"}}}}"#),clear:None,shield:None,utd:None,txn:None,redacted_by:None}]);
    }
    #[test]
    fn latest_replacement_wins_in_memory_and_in_the_journal() {
        let mut d = Directory::default();
        let mut r = RoomState::new(RoomRecord {
            id: "r".into(),
            ..Default::default()
        });
        r.events = Some(Vec::new());
        r.floor = i64::MIN;
        d.insert("r".into(), r);
        write(&mut d, 1);
        write(&mut d, 2);
        let mut one = d["r"].events()[0].rec.clone();
        one.raw = one.raw.replace("body\":\"1", "body\":\"edited");
        d.get_mut("r").unwrap().place(vec![one.clone(), one]);
        let r = &d["r"];
        assert_eq!(r.events().len(), 2);
        assert!(r.events()[0].rec.raw.contains("edited"));
        assert!(Rc::ptr_eq(&r.events()[0], r.pending().last().unwrap()));
    }
    #[test]
    fn cancel_overlap_and_late_ack() {
        let mut d = Directory::default();
        d.insert(
            "r".into(),
            RoomState::new(RoomRecord {
                id: "r".into(),
                ..Default::default()
            }),
        );
        write(&mut d, 1);
        drop(d.prepare(&mut Batch::default()).unwrap());
        assert_eq!(d["r"].pending().count(), 1);
        let one = d.prepare(&mut Batch::default()).unwrap();
        write(&mut d, 2);
        let two = d.prepare(&mut Batch::default()).unwrap();
        write(&mut d, 3);
        d.acknowledge(two);
        d.acknowledge(one);
        assert!(d["r"].dirty);
        assert_eq!(
            d["r"].pending().map(|e| e.rec.seq).collect::<Vec<_>>(),
            vec![3]
        );
        let three = d.prepare(&mut Batch::default()).unwrap();
        d.acknowledge(three);
        assert!(!d["r"].dirty);
        assert!(d.candidates.is_empty());
    }
}
