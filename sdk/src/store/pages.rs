//! A chat as it's shown, ready made and on disk: a page for every 256 positions of its history.
//!
//! - A position is an event's `seq`; page `at` holds `at << 8 .. (at + 1) << 8`. So any page is
//!   made without the ones before it, a message is found in its page by its position alone, and
//!   history that comes later fills its own pages.
//! - A page's rows are the events there that show, with what is folded onto them from anywhere in
//!   the chat (edits, reactions, votes, replies in a thread) and what they quote. Who people are,
//!   and whose receipts lie there, is added as it's read (`People`): names change, pages don't.
//! - `pages` says which there are, how many rows each has, when it begins and what it takes to
//!   guess its height at any width (`Shape`), then its real height once it has been laid out.
//!   Reading that whole table is all it takes to open a chat of any length.
//! - `links` is where everything about an event is: what's folded onto it, and what quotes it.
//! - Storing an event marks the pages it shows in as stale, in the same transaction. A stale page
//!   is made again in the background (`Store::index`), or by whoever reads it first.

use std::collections::{BTreeSet, HashMap, HashSet};
use std::rc::Rc;
use std::sync::{Arc, RwLock};

use aza_store::rusqlite::{Connection, OptionalExtension, Result as Sql, params};
use aza_store::{Change, Edit};

use super::packs::Events;
use super::{Codec, Store, hash, room_n_of, store_err};
use crate::error::Result;
use crate::model::{Ev, Event, Names};
use crate::rows::{self, Cells};
use crate::timeline::item::{Content, Kind, Quote, QuoteState, Row};
use crate::timeline::{self, Facts};

const BITS: u32 = 8;
/// Changes with what a stored row looks like: pages made before are made again.
const FORM: i64 = 2;

pub const SCHEMA: &str = "
    CREATE TABLE pages (
        room INTEGER NOT NULL, at INTEGER NOT NULL, fresh INTEGER NOT NULL DEFAULT 0, linked INTEGER NOT NULL DEFAULT 1,
        rows INTEGER, ts INTEGER, shape BLOB, height REAL, look TEXT, PRIMARY KEY (room, at)
    ) STRICT, WITHOUT ROWID;
    CREATE INDEX pages_stale ON pages (at, room) WHERE fresh = 0;
    CREATE TABLE page_rows (room INTEGER NOT NULL, at INTEGER NOT NULL, first BLOB, last BLOB, v BLOB, PRIMARY KEY (room, at)) STRICT;
    CREATE TABLE links (
        room INTEGER NOT NULL, target INTEGER NOT NULL, folds INTEGER NOT NULL, seq INTEGER NOT NULL, PRIMARY KEY (room, target, folds, seq)
    ) STRICT, WITHOUT ROWID;
    INSERT INTO pages (room, at, linked) SELECT DISTINCT room, seq >> 8, 0 FROM events;";

pub fn page_of(seq: i64) -> i64 {
    seq >> BITS
}

pub fn start_of(at: i64) -> i64 {
    at << BITS
}

/// Everyone in a chat as they are now, and what else isn't in its pages.
#[derive(Default)]
pub struct People {
    pub names: Arc<Names>,
    pub ignored: BTreeSet<String>,
    /// Whose receipt is where, and since when.
    pub receipts: Vec<(i64, String, u64)>,
    /// All of the chat's history is here: what a reply quotes and isn't, is nowhere.
    pub whole: bool,
    pub over: Arc<Over>,
}

/// What you did that the server hasn't confirmed, and the pages it shows in: those are made anew
/// with it as long as that's so.
#[derive(Default)]
pub struct Over {
    /// Reactions and edits.
    pub pending: Vec<crate::model::EvRecord>,
    /// What you deleted or took back.
    pub gone: BTreeSet<String>,
    pub pages: BTreeSet<i64>,
}

/// Stands for the sender's name in what a stored row says.
const WHO: &str = "\u{E000}";

impl People {
    fn who(&self, user: &str) -> (Option<String>, Option<String>, bool) {
        self.names.who(user)
    }

    fn quote(&self, q: &mut Quote) {
        q.name = q.sender.as_ref().and_then(|s| self.who(s).0);
        if q.preview.contains(WHO) {
            let name = q.name.clone().or_else(|| q.sender.clone()).unwrap_or_default();
            q.preview = q.preview.replace(WHO, &name);
        }
        if self.whole && q.state == QuoteState::Pending {
            q.state = QuoteState::Unavailable;
        }
    }

    /// A stored row, as it's shown now. Nothing, if it's from someone ignored.
    fn fill(&self, mut row: Row) -> Option<Row> {
        let Kind::Message(m) = &mut row.kind else { return Some(row) };
        if self.ignored.contains(&m.sender) {
            return None;
        }
        (m.name, m.avatar, m.ambiguous) = self.who(&m.sender);
        if let Content::Notice { text, .. } | Content::Call { text, .. } = &mut m.content
            && text.contains(WHO)
        {
            *text = text.replace(WHO, m.name.as_deref().unwrap_or(&m.sender));
        }
        if !self.ignored.is_empty() {
            for r in &mut m.reactions {
                r.senders.retain(|u| !self.ignored.contains(u));
            }
            m.reactions.retain(|r| !r.senders.is_empty());
        }
        if let Some(q) = &mut m.reply {
            self.quote(q);
        }
        if let Some((_, Some(q))) = &mut m.thread {
            self.quote(q);
        }
        Some(row)
    }
}

/// How much room a page takes, whatever the width. Little-endian u16s, in this order.
#[derive(Default)]
struct Shape {
    /// Messages; the runs of them by one person; notices; days that begin.
    messages: u16,
    groups: u16,
    notices: u16,
    days: u16,
    /// Messages with text, how many of them quote another, and how many have reactions.
    texts: u16,
    quotes: u16,
    reactions: u16,
    /// Pictures and videos, and how tall they are together for a width of 64.
    pictures: u16,
    tall: u16,
    /// Files, polls, places and other cards.
    cards: u16,
    /// Lines the text takes where a line holds so many ems (`EMS`).
    lines: [u16; 8],
}

const EMS: [f32; 8] = [8.0, 12.0, 16.0, 24.0, 32.0, 48.0, 64.0, 96.0];

/// About how wide a letter is, in ems of a text face.
fn em(c: char) -> f32 {
    match c {
        'i' | 'l' | 'j' | '.' | ',' | ':' | ';' | '\'' | '!' | '|' | ' ' | '(' | ')' => 0.27,
        't' | 'f' | 'r' | '-' | '"' => 0.36,
        'm' | 'w' | 'M' | 'W' | '@' | '%' => 0.86,
        'A'..='Z' => 0.67,
        '0'..='9' => 0.61,
        '\u{0}'..='\u{2FF}' => 0.54,
        '\u{300}'..='\u{36F}' | '\u{200B}'..='\u{200F}' | '\u{FE00}'..='\u{FE0F}' => 0.0,
        '\u{370}'..='\u{10FF}' => 0.58,
        _ => 1.05,
    }
}

impl Shape {
    fn text(&mut self, body: &str) {
        self.texts += 1;
        for line in body.lines() {
            // A pathological message can't outweigh the page.
            let wide: f32 = line.chars().take(1 << 16).map(em).sum();
            for (n, ems) in self.lines.iter_mut().zip(EMS) {
                // A line ends at a word, some way before its end.
                *n = n.saturating_add((wide / (ems * 0.95)).ceil().max(1.0) as u16);
            }
        }
    }

    fn of(rows: &[Row]) -> Shape {
        let mut s = Shape::default();
        let (mut day, mut before) = (0, None::<(&str, u64)>);
        for m in rows.iter().filter_map(Row::message) {
            if m.ts / 86_400_000 != day {
                day = m.ts / 86_400_000;
                s.days += 1;
                before = None;
            }
            if matches!(m.content, Content::Notice { .. }) {
                s.notices += 1;
                before = None;
                continue;
            }
            s.messages += 1;
            if before.is_none_or(|(who, at)| who != m.sender || m.ts.saturating_sub(at) >= 300_000) {
                s.groups += 1;
            }
            before = Some((&m.sender, m.ts));
            s.quotes += u16::from(m.reply.is_some());
            s.reactions += u16::from(!m.reactions.is_empty());
            match &m.content {
                Content::Text { body, .. } => s.text(body),
                Content::Media { kind, caption, media, .. } => {
                    use timeline::item::File;
                    if matches!(kind, File::Image | File::Video | File::Sticker) {
                        s.pictures += 1;
                        let aspect = media.width.zip(media.height).filter(|(w, h)| *w > 0 && *h > 0).map_or(0.75, |(w, h)| h as f32 / w as f32);
                        s.tall = s.tall.saturating_add((aspect.clamp(0.25, 1.5) * 64.0) as u16);
                    } else {
                        s.cards += 1;
                    }
                    if let Some(c) = caption {
                        s.text(c);
                    }
                }
                Content::Redacted { .. } | Content::Unread { .. } => s.text(""),
                _ => s.cards += 1,
            }
        }
        s
    }

    fn bytes(&self) -> Vec<u8> {
        [self.messages, self.groups, self.notices, self.days, self.texts, self.quotes, self.reactions, self.pictures, self.tall, self.cards]
            .iter()
            .chain(&self.lines)
            .flat_map(|n| n.to_le_bytes())
            .collect()
    }
}

/// A page's rows as stored.
struct Page {
    rows: Vec<Row>,
    ts: Option<u64>,
}

/// Makes a page from the events there.
fn make(c: &Connection, codec: Option<&Codec>, me: &str, room: i64, at: i64, over: Option<&Over>) -> Sql<Page> {
    let events = Events::new(c, codec);
    let parse = |rec: Option<crate::model::EvRecord>| -> Option<Event> {
        let mut rec = rec?;
        if over.is_some_and(|o| crate::sync::event_id_of(&rec.raw).is_some_and(|id| o.gone.contains(&id))) {
            rec.redacted_by.get_or_insert_with(|| "local".into());
        }
        Event::parse(rec)
    };
    let mine: Vec<Ev> = over.iter().flat_map(|o| &o.pending).filter_map(|r| Event::parse(r.clone())).map(Rc::new).collect();
    let stored: Vec<_> = c
        .prepare_cached("SELECT room, seq, v FROM events WHERE room = ?1 AND seq >= ?2 AND seq < ?3 ORDER BY seq")?
        .query_map(params![room, start_of(at), start_of(at + 1)], |r| events.of(r, 0))?
        .collect::<Sql<_>>()?;
    let read = &events;
    let events: Vec<Ev> = stored.into_iter().filter_map(&parse).map(Rc::new).collect();
    let ts = events.first().map(|e| e.ts);
    let shown: Vec<Ev> = events.iter().filter(|e| timeline::shown(e) && e.thread_root().is_none()).cloned().collect();
    let here: HashMap<&str, &Ev> = events.iter().map(|e| (e.event_id.as_str(), e)).collect();
    let folded = |id: &str| -> Sql<Vec<Ev>> {
        let mut st = c.prepare_cached("SELECT e.room, e.seq, e.v FROM links l JOIN events e ON e.room = l.room AND e.seq = l.seq WHERE l.room = ?1 AND l.target = ?2 AND l.folds = 1 ORDER BY l.seq")?;
        let all: Vec<_> = st.query_map(params![room, hash(id)], |r| read.of(r, 0))?.collect::<Sql<_>>()?;
        let pending = mine.iter().filter(|e| e.relates_to().is_some_and(|(_, t)| t == id)).cloned();
        Ok(all.into_iter().filter_map(&parse).map(Rc::new).chain(pending).collect())
    };
    let mut about = Vec::new();
    for e in &shown {
        about.extend(folded(&e.event_id)?);
    }
    let folds = timeline::aggregate(&shown, &about);
    let find = |id: &str| -> Option<Ev> {
        if let Some(e) = here.get(id) {
            return Some((*e).clone());
        }
        if let Some(e) = about.iter().find(|e| e.event_id == id) {
            return Some(e.clone());
        }
        let mut st = c.prepare_cached("SELECT room, seq, v FROM events WHERE h = ?1 AND room = ?2").ok()?;
        let all: Vec<_> = st.query_map(params![hash(id), room], |r| read.of(r, 0)).ok()?.collect::<Sql<_>>().ok()?;
        all.into_iter().filter_map(&parse).find(|e| e.event_id == id).map(Rc::new)
    };
    let quote = |id: &str| -> Quote {
        let Some(e) = find(id) else { return Quote { event_id: id.to_owned(), ..Default::default() } };
        let related = folded(id).unwrap_or_default();
        let agg = timeline::aggregate(std::slice::from_ref(&e), &related);
        let c = timeline::says(WHO, &|| false, &e, agg.get(id), me);
        Quote { event_id: id.to_owned(), sender: Some(e.sender.clone()), name: None, preview: c.preview(), thumbnail: c.thumbnail().map(str::to_owned), shape: c.shape(), state: QuoteState::Ready }
    };
    let ignored = BTreeSet::new();
    let facts = Facts { me, ignored: &ignored, who: &|_| (None, None, false), named: &|_| WHO.to_owned(), quote: &quote, active: &|| false };
    let rows = shown.iter().map(|e| timeline::row_of(&facts, e, folds.get(&e.event_id), vec![])).collect();
    Ok(Page { rows, ts })
}

fn pack<T: serde::Serialize + ?Sized>(rows: &T) -> Sql<Vec<u8>> {
    let fail = |e: Box<dyn std::error::Error + Send + Sync>| aza_store::rusqlite::Error::ToSqlConversionFailure(e);
    let plain = rmp_serde::to_vec(rows).map_err(|e| fail(Box::new(e)))?;
    zstd::bulk::compress(&plain, 3).map_err(|e| fail(Box::new(e)))
}

/// Pages are ours and bounded by what 256 events can say.
const MOST: usize = 64 * 1024 * 1024;

pub(super) fn unpack<T: serde::de::DeserializeOwned>(bytes: &[u8]) -> Option<T> {
    let size = usize::try_from(zstd::zstd_safe::get_frame_content_size(bytes).ok()??).ok()?.min(MOST);
    rmp_serde::from_slice(&zstd::bulk::decompress(bytes, size).ok()?).ok()
}

fn keep(tx: &Connection, room: i64, at: i64, page: &Page) -> Sql<()> {
    let (first, last) = (page.rows.first().map(pack).transpose()?, page.rows.last().map(pack).transpose()?);
    tx.prepare_cached("INSERT OR REPLACE INTO page_rows (room, at, first, last, v) VALUES (?1, ?2, ?3, ?4, ?5)")?
        .execute(params![room, at, first, last, pack(&page.rows)?])?;
    // What it was measured to be holds only for what it was.
    tx.prepare_cached("UPDATE pages SET fresh = 1, linked = 1, rows = ?3, ts = ?4, shape = ?5, height = NULL WHERE room = ?1 AND at = ?2")?
        .execute(params![room, at, page.rows.len() as i64, page.ts.map(|t| t as i64), Shape::of(&page.rows).bytes()])?;
    Ok(())
}

/// The pages where an event shows, or is quoted.
fn stale(tx: &Connection, room: i64, id: i64) -> Sql<()> {
    tx.prepare_cached("UPDATE pages SET fresh = 0 WHERE room = ?1 AND fresh = 1 AND at IN (SELECT seq >> 8 FROM events WHERE h = ?2 AND room = ?1)")?.execute(params![room, id])?;
    tx.prepare_cached("UPDATE pages SET fresh = 0 WHERE room = ?1 AND fresh = 1 AND at IN (SELECT seq >> 8 FROM links WHERE room = ?1 AND target = ?2 AND folds = 0)")?.execute(params![room, id])?;
    Ok(())
}

/// An event is what these are about, or quotes them.
fn link(tx: &Connection, room: i64, seq: i64, about: &[(String, bool)]) -> Sql<()> {
    for (target, folds) in about {
        let target = hash(target);
        let new = tx.prepare_cached("INSERT OR IGNORE INTO links (room, target, folds, seq) VALUES (?1, ?2, ?3, ?4)")?.execute(params![room, target, folds, seq])?;
        if new > 0 || *folds {
            stale(tx, room, target)?;
        }
    }
    Ok(())
}

/// Events were stored: what they're about, and which pages that changes.
pub(super) fn stored(tx: &Connection, room: i64, events: &[(i64, i64, Vec<(String, bool)>)]) -> Sql<()> {
    let mut at = HashSet::new();
    for (seq, id, about) in events {
        if at.insert(page_of(*seq)) {
            tx.prepare_cached("INSERT INTO pages (room, at) VALUES (?1, ?2) ON CONFLICT DO UPDATE SET fresh = 0")?.execute(params![room, page_of(*seq)])?;
        }
        link(tx, room, *seq, about)?;
        if !tx.prepare_cached("SELECT 1 FROM links WHERE room = ?1 AND target = ?2 LIMIT 1")?.exists(params![room, id])? {
            continue;
        }
        tx.prepare_cached("UPDATE pages SET fresh = 0 WHERE room = ?1 AND fresh = 1 AND at IN (SELECT seq >> 8 FROM links WHERE room = ?1 AND target = ?2 AND folds = 0)")?.execute(params![room, id])?;
    }
    Ok(())
}

/// An event as stored changed where it is (an edit or a redaction of it came).
pub(super) fn changed(tx: &Connection, room: i64, ev: &Event) -> Sql<()> {
    stale(tx, room, hash(&ev.event_id))?;
    for (target, _) in timeline::about(ev) {
        stale(tx, room, hash(&target))?;
    }
    Ok(())
}

pub(super) fn cleared(tx: &Connection, room: &str) -> Sql<()> {
    for t in ["pages", "page_rows", "links"] {
        tx.execute(&format!("DELETE FROM {t} WHERE room = (SELECT n FROM rooms WHERE id = ?1)"), [room])?;
    }
    Ok(())
}

type Codecs = Arc<RwLock<Option<Arc<Codec>>>>;

/// The table's rows: a chat's pages, and those still `coming` where none is.
fn listed(c: &Connection, room: &str, below: i64, only: Option<Vec<i64>>, coming: std::ops::Range<i64>, js: bool) -> Sql<(aza_store::Rows, usize)> {
    let mut cells = Cells::new(7, js);
    let mut count = 0;
    let blank = |cells: &mut Cells, at: i64| {
        cells.int(at);
        cells.int(COMING);
        (2..7).for_each(|_| cells.some(None));
    };
    if let Some(n) = room_n_of(c, room)? {
        let mut st = c.prepare_cached("SELECT at, fresh, rows, ts, shape, height, look FROM pages WHERE room = ?1 AND at < ?2 AND at >= ?3 ORDER BY at")?;
        // All of them, or each by itself.
        let spans = only.map_or_else(|| vec![(i64::MIN, below)], |o| o.into_iter().filter(|at| *at < below).map(|at| (at, at + 1)).collect());
        for (from, to) in spans {
            let (mut next, end) = (coming.start.max(from), coming.end.min(to));
            let mut rows = st.query(params![n, to, from])?;
            while let Some(r) = rows.next()? {
                let at: i64 = r.get(0)?;
                while next < at.min(end) {
                    blank(&mut cells, next);
                    next += 1;
                    count += 1;
                }
                next = next.max(at + 1);
                for k in 0..7 {
                    cells.value(r.get_ref(k)?);
                }
                count += 1;
            }
            while next < end {
                blank(&mut cells, next);
                next += 1;
                count += 1;
            }
        }
    }
    Ok((cells.done(), count))
}

/// What the table says for `fresh` of a page none of whose events are here yet.
const COMING: i64 = 2;

/// Reads pages from any thread, also one that draws: nothing here waits for the engine's.
#[derive(Clone)]
pub struct Reader {
    pub(super) db: aza_store::Store,
    codec: Codecs,
    me: Arc<str>,
    people: Arc<RwLock<HashMap<String, Arc<People>>>>,
    /// Positions of history that's on its way, by chat.
    expected: Arc<RwLock<HashMap<String, std::ops::Range<i64>>>>,
}

fn codec(all: &Codecs) -> Option<Arc<Codec>> {
    all.read().ok().and_then(|c| c.clone())
}

/// A page that has something in it beside words, or may have: the row numbers its events lie between.
pub(super) struct Media {
    pub room: i64,
    pub at: i64,
    pub first: i64,
    pub last: i64,
}

/// Pages with pictures, or with files. One that was never made says nothing of it, and counts.
pub(super) fn with_media(c: &Connection, only: Option<&HashSet<i64>>, pictures: bool, files: bool) -> Sql<Vec<Media>> {
    let mut st = c.prepare_cached("SELECT room, at, shape FROM pages ORDER BY room, at")?;
    let mut oldest = c.prepare_cached("SELECT n FROM events WHERE room = ?1 AND seq >= ?2 AND seq < ?3 ORDER BY seq LIMIT 1")?;
    let mut newest = c.prepare_cached("SELECT n FROM events WHERE room = ?1 AND seq >= ?2 AND seq < ?3 ORDER BY seq DESC LIMIT 1")?;
    let mut rows = st.query([])?;
    let mut out = Vec::new();
    while let Some(r) = rows.next()? {
        let (room, at): (i64, i64) = (r.get(0)?, r.get(1)?);
        if only.is_some_and(|o| !o.contains(&room)) {
            continue;
        }
        // As `Shape::bytes` has them: pictures are the eighth, cards the tenth.
        let count = |b: &[u8], i: usize| b.get(i * 2..i * 2 + 2).map_or(0, |b| u16::from_le_bytes([b[0], b[1]]));
        if let Some(shape) = r.get_ref(2)?.as_blob_or_null()?
            && !(pictures && count(shape, 7) > 0)
            && !(files && count(shape, 9) > 0)
        {
            continue;
        }
        let span = params![room, start_of(at), start_of(at + 1)];
        let (Some(a), Some(b)) = (oldest.query_row(span, |r| r.get::<_, i64>(0)).optional()?, newest.query_row(span, |r| r.get::<_, i64>(0)).optional()?) else { continue };
        out.push(Media { room, at, first: a.min(b), last: a.max(b) });
    }
    Ok(out)
}

/// A page's rows as they are stored, made if they aren't.
pub(super) fn rows_of(c: &Connection, codec: Option<&Codec>, room: i64, at: i64) -> Sql<Vec<Row>> {
    let made: Option<Vec<u8>> = c.prepare_cached("SELECT r.v FROM page_rows r JOIN pages p USING (room, at) WHERE r.room = ?1 AND r.at = ?2 AND p.fresh = 1")?.query_row(params![room, at], |r| r.get(0)).optional()?;
    match made.and_then(|b| unpack(&b)) {
        Some(rows) => Ok(rows),
        // Whose it is says nothing about what it is.
        None => Ok(make(c, codec, "", room, at, None)?.rows),
    }
}

/// The nearest row beyond a page, for what it says about the page's first or last.
fn beside(c: &Connection, codec: Option<&Codec>, me: &str, room: i64, at: i64, after: bool) -> Sql<Option<Row>> {
    let mut at = at;
    // Pages without a row are rare, and hardly ever follow one another.
    for _ in 0..16 {
        let sql = if after {
            "SELECT p.at, p.fresh, p.rows, r.first FROM pages p LEFT JOIN page_rows r USING (room, at) WHERE p.room = ?1 AND p.at > ?2 ORDER BY p.at LIMIT 1"
        } else {
            "SELECT p.at, p.fresh, p.rows, r.last FROM pages p LEFT JOIN page_rows r USING (room, at) WHERE p.room = ?1 AND p.at < ?2 ORDER BY p.at DESC LIMIT 1"
        };
        let next = c.prepare_cached(sql)?.query_row(params![room, at], |r| Ok((r.get::<_, i64>(0)?, r.get::<_, i64>(1)? == 1, r.get::<_, Option<Vec<u8>>>(3)?))).optional()?;
        let Some((there, fresh, row)) = next else { return Ok(None) };
        let row = if fresh { row.and_then(|b| unpack(&b)) } else {
            let mut rows = make(c, codec, me, room, there, None)?.rows;
            if after { (!rows.is_empty()).then(|| rows.swap_remove(0)) } else { rows.pop() }
        };
        if row.is_some() {
            return Ok(row);
        }
        at = there;
    }
    Ok(None)
}

impl Reader {
    pub fn new(store: &Store, me: &str) -> Reader {
        Reader { db: store.db.clone(), codec: store.codec.clone(), me: me.into(), people: Default::default(), expected: Default::default() }
    }

    pub fn expect(&self, room: &str, positions: std::ops::Range<i64>) {
        if let Ok(mut all) = self.expected.write() {
            all.insert(room.to_owned(), positions);
        }
    }

    pub fn meet(&self, room: &str, people: Option<People>) {
        if let Ok(mut all) = self.people.write() {
            match people {
                Some(p) => drop(all.insert(room.to_owned(), Arc::new(p))),
                None => drop(all.remove(room)),
            }
        }
    }

    /// A chat's pages before `below`, oldest first: which, whether made, rows, when, shape, height, and
    /// the look that was measured in.
    pub fn table(&self, room: String, below: i64, only: Option<Vec<i64>>, js: bool) -> aza_store::Pending<Vec<u8>> {
        // What's still to come has its place already, as long as it isn't here.
        let whole = self.people.read().ok().and_then(|p| p.get(&room).map(|p| p.whole)).unwrap_or(false);
        let coming = self.expected.read().ok().and_then(|e| e.get(&room).cloned()).filter(|e| !whole && !e.is_empty()).map_or(0..0, |e| page_of(e.start)..page_of(e.end - 1) + 1);
        self.db.read(move |db| {
            let (rows, count) = listed(db.raw(), &room, below, only, coming, js)?;
            Ok(rows::encode(vec![Change { edits: vec![Edit::Reset { row: 0, count }], rows, ..Default::default() }], true, js))
        })
    }

    /// Pages with what's beside them: a view for each, its last row but in view 100 how many of the
    /// rows are from before it and after it.
    pub fn pages(&self, room: String, at: Vec<i64>, js: bool) -> aza_store::Pending<Vec<u8>> {
        let people = self.people.read().ok().and_then(|p| p.get(&room).cloned()).unwrap_or_default();
        let (codecs, me) = (self.codec.clone(), self.me.clone());
        self.db.read(move |db| {
            let c = db.raw();
            let codec = codec(&codecs);
            let codec = codec.as_deref();
            let mut out = Vec::new();
            let mut about = Cells::new(3, js);
            let count = at.len();
            let Some(n) = room_n_of(c, &room)? else { return Ok(rows::encode(vec![], true, js)) };
            for (view, at) in at.into_iter().enumerate() {
                let over = Some(&*people.over).filter(|o| o.pages.contains(&at));
                let made: Option<Vec<u8>> = if over.is_some() { None } else { c
                    .prepare_cached("SELECT r.v FROM page_rows r JOIN pages p USING (room, at) WHERE r.room = ?1 AND r.at = ?2 AND p.fresh = 1")?
                    .query_row(params![n, at], |r| r.get(0)).optional()? };
                let stored: Vec<Row> = match made.and_then(|b| unpack(&b)) {
                    Some(rows) => rows,
                    None => make(c, codec, &me, n, at, over)?.rows,
                };
                let before = beside(c, codec, &me, n, at, false)?.and_then(|r| people.fill(r));
                let after = beside(c, codec, &me, n, at, true)?.and_then(|r| people.fill(r));
                about.int(at);
                about.int(before.is_some().into());
                about.int(after.is_some().into());
                let mut rows: Vec<Row> = before.into_iter().chain(stored.into_iter().filter_map(|r| people.fill(r))).chain(after).collect();
                receipts(c, codec, n, at, &people, &mut rows)?;
                out.push(Change { view, ..rows::whole(&rows, js) });
            }
            out.push(Change { view: 100, edits: vec![Edit::Reset { row: 0, count }], rows: about.done(), ..Default::default() });
            Ok(rows::encode(out, true, js))
        })
    }

    /// The page something is in: an event, or a moment.
    pub fn find(&self, room: String, event: Option<String>, ts: u64) -> aza_store::Pending<Option<i64>> {
        self.db.read(move |db| {
            let c = db.raw();
            let Some(n) = room_n_of(c, &room)? else { return Ok(None) };
            if let Some(id) = event {
                return Ok(c.prepare_cached("SELECT seq >> 8 FROM events WHERE h = ?1 AND room = ?2")?.query_row(params![hash(&id), n], |r| r.get(0)).optional()?);
            }
            Ok(c.prepare_cached("SELECT at FROM pages WHERE room = ?1 AND ts <= ?2 ORDER BY at DESC LIMIT 1")?.query_row(params![n, ts as i64], |r| r.get(0)).optional()?)
        })
    }

    /// How tall pages turned out in a look.
    pub fn measured(&self, room: String, look: String, heights: Vec<(i64, f64)>) {
        self.db.write_lazy(move |tx| {
            let c = tx.raw();
            let Some(n) = room_n_of(c, &room)? else { return Ok(()) };
            for (at, height) in heights {
                c.prepare_cached("UPDATE pages SET height = ?3, look = ?4 WHERE room = ?1 AND at = ?2 AND fresh = 1")?.execute(params![n, at, height, look])?;
            }
            Ok(())
        });
    }
}

/// Puts each receipt on the row it's at: the event's own, or the nearest shown before it.
fn receipts(c: &Connection, codec: Option<&Codec>, room: i64, at: i64, people: &People, rows: &mut [Row]) -> Sql<()> {
    let mut here: Vec<_> = people.receipts.iter().filter(|r| page_of(r.0) == at).collect();
    if here.is_empty() {
        return Ok(());
    }
    here.sort_by_key(|r| std::cmp::Reverse(r.2));
    let index: HashMap<String, usize> = rows.iter().enumerate().filter_map(|(i, r)| Some((r.message()?.event_id.clone()?, i))).collect();
    let mut st = c.prepare_cached("SELECT room, seq, v FROM events WHERE room = ?1 AND seq <= ?2 AND seq >= ?3 ORDER BY seq DESC")?;
    let events = Events::new(c, codec);
    for (seq, user, since) in here {
        let mut near = st.query(params![room, seq, start_of(at)])?;
        while let Some(r) = near.next()? {
            let id = events.of(r, 0)?.and_then(|e| crate::sync::event_id_of(&e.raw));
            let Some(i) = id.and_then(|id| index.get(&id)) else { continue };
            if let Kind::Message(m) = &mut rows[*i].kind
                && m.sender != *user
            {
                m.read_by.push((user.clone(), *since));
            }
            break;
        }
    }
    Ok(())
}

impl Store {
    /// Every stored event that's folded onto this one, oldest first.
    pub async fn about(&self, room: &str, id: &str) -> Result<Vec<Event>> {
        let (codec, room, id) = (self.codec(), room.to_owned(), id.to_owned());
        self.call(move |c| {
            let Some(n) = room_n_of(c, &room)? else { return Ok(vec![]) };
            let mut st = c.prepare_cached("SELECT e.room, e.seq, e.v FROM links l JOIN events e ON e.room = l.room AND e.seq = l.seq WHERE l.room = ?1 AND l.target = ?2 AND l.folds = 1 ORDER BY l.seq")?;
            let events = Events::new(c, codec.as_deref());
            let all: Vec<_> = st.query_map(params![n, hash(&id)], |r| events.of(r, 0))?.collect::<Sql<_>>()?;
            Ok(all.into_iter().flatten().filter_map(Event::parse).collect())
        }).await
    }

    /// Pages of an older form of this are made again.
    pub(super) async fn index_form(&self) -> Result<()> {
        let was = self.meta::<i64>("pages").await?;
        if was == Some(FORM) {
            return Ok(());
        }
        // Form 2 says what people without a name are called in the lines about them, and is otherwise the first: only pages with such lines are
        // made again (`Shape::bytes`: notices are the third number). A page that waits for it is slow to read.
        let which = if was == Some(1) { " AND (shape IS NULL OR substr(shape, 5, 2) <> x'0000')" } else { "" };
        let form = super::pack(&FORM)?;
        self.db.write(move |tx| {
            tx.run(&format!("UPDATE pages SET fresh = 0 WHERE fresh = 1{which}"), ())?;
            tx.run("INSERT OR REPLACE INTO meta (k, v) VALUES ('pages', ?1)", [form])
        }).await?;
        Ok(())
    }

    /// Makes a few of the pages that are stale, those of one chat first, the newest first. Answers
    /// which. A chat's last two are left: they change with every message, and are shown as it does.
    pub async fn index(&self, me: &str, first: Option<String>, count: u32, ends: bool) -> Result<Vec<(String, i64)>> {
        let (codec, me) = (self.codec(), me.to_owned());
        let made = self.db.write(move |tx| {
            let c = tx.raw();
            let n = match &first {
                Some(id) => room_n_of(c, id)?,
                None => None,
            };
            let mut wanted: Vec<(i64, i64, bool)> = Vec::new();
            if let Some(n) = n {
                wanted = c.prepare_cached("SELECT room, at, linked FROM pages WHERE room = ?1 AND fresh = 0 AND (?3 OR at < (SELECT max(at) FROM pages WHERE room = ?1) - 1) ORDER BY at DESC LIMIT ?2")?
                    .query_map(params![n, count, ends], |r| Ok((r.get(0)?, r.get(1)?, r.get::<_, i64>(2)? == 1)))?.collect::<Sql<_>>()?;
            }
            if wanted.is_empty() {
                wanted = c.prepare_cached("SELECT room, at, linked FROM pages p WHERE fresh = 0 AND (?2 OR at < (SELECT max(at) FROM pages q WHERE q.room = p.room) - 1) ORDER BY at DESC LIMIT ?1")?
                    .query_map(params![count, ends], |r| Ok((r.get(0)?, r.get(1)?, r.get::<_, i64>(2)? == 1)))?.collect::<Sql<_>>()?;
            }
            let mut out = Vec::with_capacity(wanted.len());
            for (room, at, linked) in wanted {
                if !linked {
                    let events = Events::new(c, codec.as_deref());
                    let all: Vec<_> = c.prepare_cached("SELECT room, seq, v FROM events WHERE room = ?1 AND seq >= ?2 AND seq < ?3")?
                        .query_map(params![room, start_of(at), start_of(at + 1)], |r| Ok((r.get::<_, i64>(1)?, events.of(r, 0)?)))?.collect::<Sql<_>>()?;
                    for (seq, rec) in all {
                        if let Some(ev) = rec.and_then(Event::parse) {
                            link(c, room, seq, &timeline::about(&ev))?;
                        }
                    }
                }
                keep(c, room, at, &make(c, codec.as_deref(), &me, room, at, None)?)?;
                out.push((c.prepare_cached("SELECT id FROM rooms WHERE n = ?1")?.query_row([room], |r| r.get::<_, String>(0))?, at));
            }
            Ok(out)
        });
        made.await.map_err(store_err)
    }
}

#[cfg(all(test, not(target_arch = "wasm32")))]
mod tests {
    use super::*;
    use crate::model::EvRecord;
    use crate::store::Batch;
    use serde_json::{Value, json};

    const ROOM: &str = "!a:x";

    fn event(seq: i64, v: Value) -> EvRecord {
        let mut v = v;
        v["event_id"] = json!(format!("$m{seq}"));
        if v.get("sender").is_none() {
            v["sender"] = json!("@a:x");
        }
        v["origin_server_ts"] = json!(1_640_000_000_000_i64 + seq * 150_000);
        EvRecord { seq, raw: v.to_string(), clear: None, shield: None, utd: None, txn: None, redacted_by: None }
    }

    fn says(seq: i64, body: &str) -> EvRecord {
        event(seq, json!({ "type": "m.room.message", "content": { "msgtype": "m.text", "body": body } }))
    }

    async fn put(s: &Store, all: Vec<EvRecord>) {
        let mut b = Batch::default();
        all.iter().for_each(|e| b.event(ROOM, e).unwrap());
        s.commit(b, false).await.unwrap();
    }

    /// The rows of a page, with those beside it, as text: who, what, and what's folded onto it.
    async fn page(r: &Reader, at: i64) -> Vec<String> {
        let read = r.db.read({ let (codecs, me) = (r.codec.clone(), r.me.clone()); let people = r.people.read().unwrap().get(ROOM).cloned().unwrap_or_default(); move |db| {
            let c = db.raw();
            let n = room_n_of(c, ROOM)?.unwrap();
            let made: Option<Vec<u8>> = c.prepare_cached("SELECT r.v FROM page_rows r JOIN pages p USING (room, at) WHERE r.room = ?1 AND r.at = ?2 AND p.fresh = 1")?.query_row(params![n, at], |r| r.get(0)).optional()?;
            let rows: Vec<Row> = match made { Some(b) => unpack(&b).unwrap(), None => make(c, codec(&codecs).as_deref(), &me, n, at, None)?.rows };
            Ok(rows.into_iter().filter_map(|r| people.fill(r)).map(|r| {
                let m = r.message().unwrap();
                format!("{}|{}|{}|{}|{}", m.name.as_deref().unwrap_or(&m.sender), m.content.preview(), m.edited, m.reactions.iter().map(|r| format!("{}{}", r.key, r.senders.len())).collect::<String>(), m.reply.as_ref().map(|q| q.preview.clone()).unwrap_or_default())
            }).collect::<Vec<_>>())
        }});
        read.await.unwrap()
    }

    fn run(f: impl Future<Output = ()>) {
        tokio::runtime::Builder::new_current_thread().build().unwrap().block_on(f);
    }

    #[test]
    fn pages_still_on_their_way_are_told_from_those_that_are_here() {
        run(async {
            let dir = std::env::temp_dir().join(format!("chat-coming-{}", std::process::id()));
            let _ = std::fs::remove_dir_all(&dir);
            let s = Store::open(dir.to_str().unwrap(), &[0; 32]).await.unwrap();
            put(&s, (1024..1536).map(|n| says(n, "here")).collect()).await;
            let of = |only: Option<Vec<i64>>| s.db.read(move |db| {
                let (rows, count) = listed(db.raw(), ROOM, 6, only, 0..5, false)?;
                Ok((0..count).map(|i| (rows.int(i, 0), rows.int(i, 1) == COMING)).collect::<Vec<_>>())
            });
            assert_eq!(of(None).await.unwrap(), [(0, true), (1, true), (2, true), (3, true), (4, false), (5, false)]);
            assert_eq!(of(Some(vec![2, 5])).await.unwrap(), [(2, true), (5, false)]);
            s.close();
            std::fs::remove_dir_all(dir).unwrap();
        });
    }

    #[test]
    fn a_page_is_always_what_its_events_say() {
        run(async {
            let dir = std::env::temp_dir().join(format!("chat-pages-{}", std::process::id()));
            let _ = std::fs::remove_dir_all(&dir);
            let s = Store::open(dir.to_str().unwrap(), &[0; 32]).await.unwrap();
            let r = Reader::new(&s, "@a:x");
            let mut all: Vec<_> = (0..2048).map(|n| says(n, &format!("number {n}"))).collect();
            all[600] = event(600, json!({ "type": "m.room.message", "content": { "msgtype": "m.text", "body": "a reply", "m.relates_to": { "m.in_reply_to": { "event_id": "$m3" } } } }));
            all[601] = event(601, json!({ "type": "m.room.topic", "state_key": "", "content": { "topic": "tea" } }));
            put(&s, all).await;
            while !s.index("@a:x", None, 8, false).await.unwrap().is_empty() {}
            assert_eq!(page(&r, 0).await[3], "a|number 3|false||");
            assert_eq!(page(&r, 2).await[600 - 512], "a|a reply|false||number 3");
            // Later events change pages far above them, and what quotes those.
            put(&s, vec![
                event(2048, json!({ "type": "m.reaction", "sender": "@b:x", "content": { "m.relates_to": { "rel_type": "m.annotation", "event_id": "$m3", "key": "👍" } } })),
                event(2049, json!({ "type": "m.room.message", "content": { "msgtype": "m.text", "body": "* three", "m.new_content": { "msgtype": "m.text", "body": "three" }, "m.relates_to": { "rel_type": "m.replace", "event_id": "$m3" } } })),
            ]).await;
            for _ in 0..2 {
                assert_eq!(page(&r, 0).await[3], "a|three|true|👍1|");
                assert_eq!(page(&r, 2).await[600 - 512], "a|a reply|false||three");
                while !s.index("@a:x", None, 8, false).await.unwrap().is_empty() {}
            }
            // The reaction is taken back, and the edited message deleted.
            put(&s, vec![event(2050, json!({ "type": "m.room.redaction", "redacts": "$m2048", "content": {} }))]).await;
            assert_eq!(page(&r, 0).await[3], "a|three|true||");
            while !s.index("@a:x", None, 8, false).await.unwrap().is_empty() {}
            put(&s, vec![event(2051, json!({ "type": "m.room.redaction", "redacts": "$m3", "content": {} }))]).await;
            assert_eq!(page(&r, 0).await[3], "a|Deleted|false||");
            assert_eq!(page(&r, 2).await[600 - 512], "a|a reply|false||Deleted");
            // Names are as they are now, also in what a notice says.
            let mut names = Names::default();
            names.by_user.insert("@a:x".into(), crate::model::Named { name: "Ada".into(), avatar: None, membership: "join".into(), ambiguous: false });
            r.meet(ROOM, Some(People { names: Arc::new(names), ..Default::default() }));
            assert_eq!(page(&r, 2).await[601 - 512], "Ada|Ada changed the topic to “tea”|false||");
            assert_eq!(r.find(ROOM.into(), Some("$m600".into()), 0).await.unwrap(), Some(2));
            assert_eq!(r.find(ROOM.into(), None, 1_640_000_000_000 + 700 * 150_000).await.unwrap(), Some(2));
            s.close();
            std::fs::remove_dir_all(dir).unwrap();
        });
    }

    /// A new form has every page made again: what that takes, and what's read meanwhile.
    /// `cargo test --lib pages::tests::a_new_form -- --ignored --nocapture`; ROOMS and EACH say how many.
    #[test]
    #[ignore = "a whole account"]
    fn a_new_form() {
        run(async {
            use std::time::Instant;
            let many = |name: &str, or: i64| std::env::var(name).ok().and_then(|n| n.parse().ok()).unwrap_or(or);
            let (rooms, each) = (many("ROOMS", 200), many("EACH", 1024));
            let dir = std::env::temp_dir().join(format!("chat-new-form-{}", std::process::id()));
            let _ = std::fs::remove_dir_all(&dir);
            let open = async || Store::open(dir.to_str().unwrap(), &[7; 32]).await.unwrap();
            let s = open().await;
            let room = |r: i64| format!("!{r}:x");
            for r in 0..rooms {
                let mut b = Batch::default();
                for n in 0..each {
                    let v = match n % 16 {
                        // Who comes and goes is in one page of eight.
                        3 if (n >> 8) % 8 == r % 8 || each < 2048 && (n >> 8) == 0 && r % 2 == 0 => json!({ "type": "m.room.member", "state_key": "@nameless:x", "sender": "@nameless:x", "content": { "membership": if n % 32 == 3 { "join" } else { "leave" } } }),
                        5 => json!({ "type": "m.reaction", "sender": "@b:x", "content": { "m.relates_to": { "rel_type": "m.annotation", "event_id": format!("$m{}", n - 2), "key": "👍" } } }),
                        7 => json!({ "type": "m.room.message", "content": { "msgtype": "m.image", "body": "IMG_2044.jpg", "url": "mxc://x/abcdefghijkl", "info": { "w": 1200, "h": 1600 } } }),
                        _ => json!({ "type": "m.room.message", "content": { "msgtype": "m.text", "body": format!("message {n} of {r}, and some more words as people write them") } }),
                    };
                    b.event(&room(r), &event(n, v)).unwrap();
                }
                s.commit(b, false).await.unwrap();
            }
            while s.compact().await.unwrap() {}
            while !s.index("@a:x", None, 8, true).await.unwrap().is_empty() {}
            // The processor's time, whatever else this Mac is at.
            let cpu = || {
                let mut u: libc::rusage = unsafe { std::mem::zeroed() };
                unsafe { libc::getrusage(libc::RUSAGE_SELF, &mut u) };
                let ms = |t: libc::timeval| t.tv_sec as f64 * 1e3 + f64::from(t.tv_usec) / 1e3;
                ms(u.ru_utime) + ms(u.ru_stime)
            };
            let read = |s: &Store| {
                let began = cpu();
                let r = Reader::new(s, "@a:x");
                let (mut all, mut took) = (Vec::new(), Vec::new());
                for i in 0..512 {
                    let t = Instant::now();
                    all.push(r.pages(room(i % rooms), vec![i % (each >> 8).max(1)], false).wait().unwrap());
                    took.push(t.elapsed().as_secs_f64() * 1e3);
                }
                took.sort_by(f64::total_cmp);
                println!("  a page read: median {:.2} ms, slowest 1% {:.2} ms; {:.2} ms of processor each", took[256], took[506], (cpu() - began) / 512.0);
                (all, r.table(room(0), i64::MAX, None, false).wait().unwrap())
            };
            println!("{rooms} chats of {each}, as they are");
            let (before, table) = read(&s);
            // As the engine before left it.
            s.db.write(|tx| tx.run("INSERT OR REPLACE INTO meta (k, v) VALUES ('pages', ?1)", [crate::store::pack(&(FORM - 1)).unwrap()])).await.unwrap();
            s.close();
            let t = Instant::now();
            let s = open().await;
            println!("opened with a new form in {:.1} ms", t.elapsed().as_secs_f64() * 1e3);
            let (stale, their) = read(&s);
            assert!(stale == before, "a page that waits to be made again says the same meanwhile");
            assert_eq!((their.len(), table.len()), (table.len(), their.len()), "and takes the same room");
            let (t, mut pages, mut longest, began) = (Instant::now(), 0, 0f64, cpu());
            loop {
                let one = Instant::now();
                let made = s.index("@a:x", None, 8, true).await.unwrap().len();
                longest = longest.max(one.elapsed().as_secs_f64() * 1e3);
                pages += made;
                if made == 0 { break }
            }
            println!("{pages} pages made again in {:.2} s, eight at a time, which a message being stored waits for: {longest:.1} ms at most; {:.2} ms of processor a page", t.elapsed().as_secs_f64(), (cpu() - began) / f64::from(pages.max(1) as u32));
            assert!(read(&s).0 == before);
            s.close();
            std::fs::remove_dir_all(dir).unwrap();
        });
    }

    /// `cargo test --release --lib pages::tests::five_years -- --ignored --nocapture`
    #[test]
    #[ignore = "a million messages"]
    fn five_years() {
        run(async {
            use std::time::Instant;
            let dir = std::env::temp_dir().join("chat-five-years");
            let _ = std::fs::remove_dir_all(&dir);
            let s = Store::open(dir.to_str().unwrap(), &[7; 32]).await.unwrap();
            let r = Reader::new(&s, "@a:x");
            let total: i64 = std::env::var("MESSAGES").ok().and_then(|n| n.parse().ok()).unwrap_or(1 << 20);
            let words = "the quick coffee we had yesterday near your place was really good so shall go again on friday if it does not rain okay maybe later tonight then see you there haha what do they think about this one no idea honestly but sounds fun".split(' ').collect::<Vec<_>>();
            let mut seed = 7u64;
            let mut next = |n: u64| { seed = seed.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407); (seed >> 33) % n };
            let begin = Instant::now();
            let mut n = total;
            while n > 0 {
                let mut b = Batch::default();
                for _ in 0..16384.min(n) {
                    n -= 1;
                    let len = if next(32) == 0 { 60 + next(200) } else { 1 + next(16) };
                    let mut body: Vec<String> = (0..len).map(|_| words[next(words.len() as u64) as usize].to_owned()).collect();
                    // People say more than forty words: names, places, typos.
                    if next(4) == 0 { body.push((0..3).map(|_| ["ka", "lo", "mi", "ter", "su", "ne", "var", "co", "ri", "pen", "dal", "ho", "es", "ju", "bra", "fi"][next(16) as usize]).collect()) }
                    let sender = format!("@{}:x", ["a", "b"][next(2) as usize]);
                    let back = |by: u64| format!("$m{}", (n - 1 - by as i64).max(0));
                    let v = match next(32) {
                        0..4 => json!({ "type": "m.reaction", "sender": sender, "content": { "m.relates_to": { "rel_type": "m.annotation", "event_id": back(next(8)), "key": "👍" } } }),
                        4 | 5 => json!({ "type": "m.room.message", "sender": sender, "content": { "msgtype": "m.text", "body": body.join(" "), "m.relates_to": { "m.in_reply_to": { "event_id": back(next(64)) } } } }),
                        6 => json!({ "type": "m.room.message", "sender": sender, "content": { "msgtype": "m.image", "body": "IMG_2044.jpg", "url": format!("mxc://x/{n}abcdefghijkl"), "info": { "w": 1200, "h": 1600, "size": 400000, "mimetype": "image/jpeg", "xyz.amorgan.blurhash": "LKO2?U%2Tw=w]~RBVZRi};RPxuwH" } } }),
                        7 if next(4) == 0 => json!({ "type": "m.room.message", "sender": sender, "content": { "msgtype": "m.text", "body": "* fixed", "m.new_content": { "msgtype": "m.text", "body": body.join(" ") }, "m.relates_to": { "rel_type": "m.replace", "event_id": back(next(4)) } } }),
                        _ => json!({ "type": "m.room.message", "sender": sender, "content": { "msgtype": "m.text", "body": body.join(" ") } }),
                    };
                    let e = event(n, v);
                    b.event(ROOM, &e).unwrap();
                }
                s.commit(b, false).await.unwrap();
            }
            println!("stored {total} events in {:.1} s", begin.elapsed().as_secs_f64());
            let t = Instant::now();
            while s.compact().await.unwrap() {}
            println!("compacted in {:.1} s", t.elapsed().as_secs_f64());
            let (t, mut pages) = (Instant::now(), 0);
            loop {
                let made = s.index("@a:x", None, 8, false).await.unwrap().len();
                pages += made;
                if made == 0 { break }
            }
            println!("{pages} pages in {:.1} s", t.elapsed().as_secs_f64());
            let sizes: Vec<(String, i64)> = s.db.read(|db| Ok(db.raw().prepare("SELECT name, sum(pgsize) FROM dbstat GROUP BY name ORDER BY 2 DESC LIMIT 14").and_then(|mut q| q.query_map([], |r| Ok((r.get(0)?, r.get(1)?)))?.collect::<Sql<Vec<_>>>()).unwrap_or_default())).await.unwrap();
            for (name, bytes) in sizes { println!("  {name}: {:.1} MB", bytes as f64 / 1e6) }
            let blobs: (i64, i64) = s.db.read(|db| Ok(db.raw().query_row("SELECT sum(length(v)), sum(length(first) + length(last)) FROM page_rows", [], |r| Ok((r.get(0)?, r.get(1)?)))?)).await.unwrap();
            println!("page rows {:.1} MB, edges {:.1} MB", blobs.0 as f64 / 1e6, blobs.1 as f64 / 1e6);
            s.close();
            for e in std::fs::read_dir(&dir).unwrap() { let e = e.unwrap(); println!("  {:?} {:.1} MB", e.file_name(), e.metadata().unwrap().len() as f64 / 1e6) }
            let s = Store::open(dir.to_str().unwrap(), &[7; 32]).await.unwrap();
            let r2 = Reader::new(&s, "@a:x");
            drop(r);
            for _ in 0..3 {
                let t = Instant::now();
                let bytes = r2.table(ROOM.into(), i64::MAX, None, false).wait().unwrap();
                println!("the whole table: {:.2} ms, {} KB", t.elapsed().as_secs_f64() * 1e3, bytes.len() / 1024);
            }
            let mut took: Vec<f64> = (0..1000).map(|_| { let at = next((total >> 8) as u64 - 2) as i64; let t = Instant::now(); r2.pages(ROOM.into(), vec![at], false).wait().unwrap(); t.elapsed().as_secs_f64() * 1e3 }).collect();
            took.sort_by(f64::total_cmp);
            println!("a page from anywhere: median {:.2} ms, slowest 1% {:.2} ms, worst {:.2} ms", took[500], took[990], took[999]);
            for whole in ["coffee tonight", "kaloter", "friday kalo", "nowhere", "good rain coffee friday"] {
                let mut each = Vec::new();
                for n in 1..=whole.len() {
                    let t = Instant::now();
                    let hits = s.search(whole[..n].into(), None, Default::default(), None, 101, true).await.unwrap().len();
                    each.push(format!("{:.0} ({hits})", t.elapsed().as_secs_f64() * 1e3));
                }
                println!("search, ms (found) for each letter of {whole:?}: {}", each.join(" "));
            }
            let t = Instant::now();
            s.db.read(|db| { let c = db.raw(); for at in 0..32 { make(c, None, "@a:x", 1, at * 100, None)?; } Ok(()) }).await.unwrap();
            println!("(made, not read: {:.2} ms a page without its dictionary)", t.elapsed().as_secs_f64() * 1e3 / 32.0);
            s.close();
        });
    }
}
