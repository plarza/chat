//! What this engine answers, asked for by name: the C core (core/) is held against it in core/tests, on many more inputs than anyone would write
//! down. Goes with this engine.

use std::panic::{AssertUnwindSafe, catch_unwind};
use std::rc::Rc;

use serde::Deserialize;
use serde_json::{Value, json};

use crate::model::{Ev, EvRecord, Event, RoomRecord};
use crate::room::{self, Emote};
use crate::rows::{self, Cells, Listed, Shown};
use crate::timeline::item::{Quote, QuoteState};
use crate::timeline;

const ME: &str = "@me:x";

#[derive(PartialEq)]
struct Line(String, Option<i64>);
impl Shown for Line {
    const COLUMNS: usize = 3;
    fn put(&self, row: &mut Cells) {
        row.text(&self.0);
        row.number(self.1.map(|n| n as u64));
        row.list(&vec![Emote(self.0.clone(), "é".into()); self.1.unwrap_or(0) as usize % 3]);
    }
}
impl Listed for Line {
    fn id(&self) -> &str {
        &self.0
    }
}

/// JSON in, bytes out. Nothing when it broke.
fn answer(name: &str, arg: &str) -> Option<Vec<u8>> {
    let json = |v: Value| Some(v.to_string().replace("3e+19", "3e19").into_bytes()); // two ways to write a number
    let a: Value = serde_json::from_str(arg).ok()?;
    match name {
        "render" => Some(crate::markdown::render(a.as_str()?).into_bytes()),
        "message" => json(crate::markdown::of_message(&a)),
        "event_pack" => rmp_serde::to_vec_named(&serde_json::from_value::<EvRecord>(a).ok()?).ok(),
        "event" => json(serde_json::from_value(a).ok().and_then(Event::parse).map_or(Value::Null, |e| {
            json!({
                "about": timeline::about(&e), "content": e.content, "encrypted": e.encrypted, "id": e.event_id, "kind": e.kind, "prev": e.prev_content,
                "redacted": e.redacted, "reply": e.reply_to(), "sender": e.sender, "shown": timeline::shown(&e), "state_key": e.state_key,
                "thread": e.thread_root(), "ts": e.ts, "txn": e.txn_id(),
            })
        })),
        "room_pack" => rmp_serde::to_vec_named(&serde_json::from_value::<RoomRecord>(a).ok()?).ok(),
        "room" => json(serde_json::from_value::<RoomRecord>(a).map_or(Value::Null, |r| {
            json!({
                "callers": timeline::call_participants(&r), "encrypted": r.is_encrypted(), "heroes": room::heroes(&r, ME), "inviter": room::inviter(&r, ME),
                "name": room::name(&r, ME), "space": r.is_space(),
            })
        })),
        "store" => crate::store::oracle::run(&a),
        "store_dump" => crate::store::oracle::dump(&a),
        "schema" => json(json!(crate::store::steps())),
        "runs" => {
            use crate::timeline::chunks;
            let (mut rec, mut known, mut out) = (RoomRecord::default(), std::collections::HashMap::new(), vec![]);
            for step in a.as_array()? {
                let sync = step[0] == "sync";
                let at = if sync { 2 } else { 1 };
                let ids: Vec<Option<String>> = step.as_array()?[at + 1..].iter().map(|v| v.as_str().map(str::to_owned)).collect();
                let events: Vec<_> = ids.iter().map(|id| EvRecord { seq: 0, raw: id.clone().unwrap_or_default(), clear: None, shield: None, utd: None, txn: None, redacted_by: None }).collect();
                let gap = chunks::next_to_fill(&rec);
                let (older, newer) = if sync {
                    chunks::apply_sync(&mut rec, events, &ids, step[1] == true, step[at].as_str(), &known)
                } else if gap.is_some() || rec.chunks.is_empty() {
                    (chunks::apply_back(&mut rec, gap.unwrap_or(0), events, &ids, step[at].as_str(), &known), vec![])
                } else {
                    continue;
                };
                let mut now = vec![];
                for (e, new) in older.into_iter().map(|e| (e, false)).chain(newer.into_iter().map(|e| (e, true))) {
                    known.insert(e.raw.clone(), e.seq);
                    now.push(json!([e.raw, e.seq, new]));
                }
                now.extend(rec.chunks.iter().map(|c| json!([c.id, c.lo, c.hi, c.back])));
                now.extend([json!(chunks::next_to_fill(&rec).map_or(-1, |i| i as i64)), json!(chunks::shown_from(&rec)), json!(chunks::complete(&rec))]);
                out.push(Value::Array(now));
            }
            json(Value::Array(out))
        }
        "machine" => json(crate::oracle_machine::answer(&a)?),
        "keys" => json(crate::oracle_keys::answer(&a)?),
        "power" => {
            let p = room::members::Power::of(&serde_json::from_value(a).ok()?);
            json(json!(["@a:x", "@b:x", "@me:x", "@c:y.org"].map(|u| {
                json!([p.user(u), p.can(u, "invite"), p.can(u, "kick"), p.can(u, "ban"), p.can(u, "redact"), p.can_send(u, "m.room.message", false), p.can_send(u, "m.room.name", true)])
            })))
        }
        "rules" => {
            let rec: RoomRecord = serde_json::from_value(a["room"].clone()).ok()?;
            let e = Event::parse(serde_json::from_value(a["event"].clone()).ok()?)?;
            let rules = Some(&a["rules"]["global"]).filter(|g| !g.is_null()).map(|g| ruma::push::Ruleset::deserialize(g).unwrap());
            let rules = rules.unwrap_or_else(|| ruma::push::Ruleset::server_default(&ruma::OwnedUserId::try_from(ME).unwrap()));
            let (tells, loud) = room::push::evaluate(&rules, &room::push::context_of(&rec, ME)?, &e);
            json(json!([tells, loud, room::push::mode_of(&a["rules"]["global"], &rec.id)]))
        }
        "rows" => {
            let rec: RoomRecord = serde_json::from_value(a["room"].clone()).ok()?;
            let events = |k: &str| -> Vec<Ev> { a[k].as_array().unwrap().iter().filter_map(|e| Event::parse(serde_json::from_value(e.clone()).ok()?)).map(Rc::new).collect() };
            let (base, more) = (events("events"), events("more"));
            let agg = timeline::aggregate(&base, &more);
            let quote = |id: &str| match base.iter().rev().find(|e| e.event_id == id) {
                Some(e) => {
                    let c = timeline::content(&rec, e, agg.get(id), ME);
                    Quote {
                        event_id: id.into(),
                        sender: Some(e.sender.clone()),
                        name: timeline::profile(&rec, &e.sender).0,
                        preview: c.preview(),
                        thumbnail: c.thumbnail().map(str::to_owned),
                        shape: c.shape(),
                        state: QuoteState::Ready,
                    }
                }
                None => Quote { event_id: id.into(), state: if id == "$gone" { QuoteState::Unavailable } else { QuoteState::Pending }, ..Default::default() },
            };
            let facts = timeline::Facts {
                me: ME,
                ignored: &["@c:y.org".to_owned()].into(),
                who: &|u| timeline::profile(&rec, u),
                named: &|u| timeline::display_name(&rec, u),
                quote: &quote,
                active: &|| timeline::rec_call_active(&rec),
            };
            let readers = [("@a:x".to_owned(), 5), ("@b:x".to_owned(), 4)];
            let rows: Vec<_> = base.iter().enumerate().map(|(i, e)| timeline::row_of(&facts, e, agg.get(&e.event_id), readers[..i % 3].to_vec())).collect();
            Some(rows::whole(&rows, false).rows.into_bytes()).filter(|b| !b.is_empty())
        }
        "diff" => {
            let of = |k: &str| a[k].as_array().unwrap().iter().map(|l| Rc::new(Line(l[0].as_str().unwrap().into(), l[1].as_i64()))).collect::<Vec<_>>();
            Some(rows::encode(rows::change(&of("old"), &of("new"), false).into_iter().collect(), false, false))
        }
        _ => None,
    }
}

/// `out` gets the answer, to be given back to `oracle_free`. False when Rust broke on it.
///
/// # Safety
/// The texts are UTF-8 and so long.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn oracle(name: *const u8, name_len: usize, arg: *const u8, arg_len: usize, out: *mut *mut u8, out_len: *mut usize) -> bool {
    // SAFETY: as above.
    let (name, arg) = unsafe { (std::slice::from_raw_parts(name, name_len), std::slice::from_raw_parts(arg, arg_len)) };
    let (Ok(name), Ok(arg)) = (std::str::from_utf8(name), std::str::from_utf8(arg)) else { return false };
    static QUIET: std::sync::Once = std::sync::Once::new();
    QUIET.call_once(|| if std::env::var_os("ORACLE_SAYS").is_none() { std::panic::set_hook(Box::new(|_| ())) });
    let Ok(Some(bytes)) = catch_unwind(AssertUnwindSafe(|| answer(name, arg))) else { return false };
    let bytes = Box::leak(bytes.into_boxed_slice());
    // SAFETY: C's own.
    unsafe {
        *out_len = bytes.len();
        *out = bytes.as_mut_ptr();
    }
    true
}

/// # Safety
/// From `oracle`, once.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn oracle_free(at: *mut u8, len: usize) {
    drop(unsafe { Box::from_raw(std::ptr::slice_from_raw_parts_mut(at, len)) });
}
