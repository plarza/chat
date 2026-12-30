//! A timeline's rows, as the screens are given them.

use serde::{Deserialize, Serialize};

use crate::rows::{Cells, Listed, Shown};

#[derive(Clone, Debug, Default, PartialEq, Serialize, Deserialize)]
pub struct Media {
    /// The media source, as JSON: `{"url": "mxc://…"}`, or an encrypted file with its keys.
    pub source: String,
    pub thumbnail: Option<String>,
    pub mimetype: Option<String>,
    pub size: Option<u64>,
    pub width: Option<u64>,
    pub height: Option<u64>,
    pub blurhash: Option<String>,
    pub duration_ms: Option<u64>,
    pub animated: bool,
}

#[derive(Clone, Copy, Debug, PartialEq, Serialize, Deserialize)]
pub enum Say {
    Text,
    Notice,
    Emote,
}

#[derive(Clone, Copy, Debug, PartialEq, Serialize, Deserialize)]
pub enum File {
    Image,
    Video,
    Audio,
    Voice,
    File,
    Sticker,
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub struct Answer {
    pub id: String,
    pub text: String,
    pub votes: u64,
    pub mine: bool,
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub enum Content {
    Text { say: Say, body: String, html: Option<String>, mentions: Vec<String> },
    Media { kind: File, filename: String, caption: Option<String>, html: Option<String>, media: Media, waveform: Vec<u64> },
    Location { body: String, geo: String },
    Poll { question: String, answers: Vec<Answer>, ended: bool, most: u64 },
    Redacted { reason: Option<String> },
    /// An encrypted message that can't be read, and why.
    Unread { cause: String },
    /// Something that happened to the chat, in words. `update`: to the chat itself (who's in it, its
    /// names, topic, settings), not something said.
    Notice { text: String, user: Option<String>, update: bool },
    Call { text: String, active: bool },
    Unsupported { kind: String },
}

impl Content {
    /// Its one line, for the chat list and quotes.
    pub fn preview(&self) -> String {
        match self {
            Content::Text { say: Say::Emote, body, .. } => format!("* {}", named(body)),
            Content::Text { body, .. } => named(body),
            Content::Media { caption: Some(c), .. } if !c.is_empty() => named(c),
            Content::Media { kind, filename, .. } => match kind {
                File::Image => "Photo".into(),
                File::Video => "Video".into(),
                File::Audio => "Audio".into(),
                File::Voice => "Voice message".into(),
                File::Sticker => "Sticker".into(),
                File::File => filename.clone(),
            },
            Content::Location { .. } => "Location".into(),
            Content::Poll { question, .. } => question.clone(),
            Content::Redacted { .. } => "Deleted".into(),
            Content::Unread { .. } => "Encrypted message".into(),
            Content::Notice { text, .. } | Content::Call { text, .. } => text.clone(),
            Content::Unsupported { .. } => String::new(),
        }
    }

    /// The picture shown beside that line.
    pub fn thumbnail(&self) -> Option<&str> {
        match self {
            Content::Media { kind: File::Video, media, .. } => media.thumbnail.as_deref(),
            Content::Media { kind: File::Image | File::Sticker, media, .. } => Some(media.thumbnail.as_deref().unwrap_or(&media.source)),
            _ => None,
        }
    }
    /// How wide and high that is.
    pub fn shape(&self) -> Option<(u32, u32)> {
        match self {
            Content::Media { kind: File::Image | File::Sticker | File::Video, media, .. } => Some((media.width?.try_into().ok()?, media.height?.try_into().ok()?)),
            _ => None,
        }
    }
}

/// Whom a text names is a link in it, "[Mira](https://matrix.to/#/@mira:aza.network)": in one line of it that's "@Mira", as it was written.
fn named(text: &str) -> String {
    const LINK: &str = "](https://matrix.to/#/@";
    let (mut out, mut rest) = (String::new(), text);
    while let Some(at) = rest.find(LINK) {
        let after = &rest[at + LINK.len()..];
        match (rest[..at].rfind(['[', '\n']).filter(|&o| rest[o..].starts_with('[') && o + 1 < at), after.find(')')) {
            (Some(open), Some(end)) => {
                out.push_str(&rest[..open]);
                let label = &rest[open + 1..at];
                if !label.starts_with('@') {
                    out.push('@');
                }
                out.push_str(label);
                rest = &after[end + 1..];
            }
            _ => {
                out.push_str(&rest[..at + LINK.len()]);
                rest = after;
            }
        }
    }
    out + rest
}

/// Another message in small: what a reply quotes, a thread's latest.
#[derive(Clone, Debug, Default, PartialEq, Serialize, Deserialize)]
pub struct Quote {
    pub event_id: String,
    pub sender: Option<String>,
    pub name: Option<String>,
    pub preview: String,
    pub thumbnail: Option<String>,
    /// How wide and high that picture is, where it says so.
    #[serde(default)]
    pub shape: Option<(u32, u32)>,
    pub state: QuoteState,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Serialize, Deserialize)]
pub enum QuoteState {
    Ready,
    /// Being fetched.
    #[default]
    Pending,
    Unavailable,
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub struct Reaction {
    pub key: String,
    /// Who, the first first.
    pub senders: Vec<String>,
    pub mine: bool,
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub enum Sending {
    Going(Option<(u64, u64)>),
    Failed { error: String, recoverable: bool },
    Sent,
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub struct Message {
    pub event_id: Option<String>,
    pub txn: Option<String>,
    pub sender: String,
    pub name: Option<String>,
    pub avatar: Option<String>,
    /// Another member goes by the same name.
    pub ambiguous: bool,
    pub own: bool,
    pub ts: u64,
    pub content: Content,
    pub edited: bool,
    pub editable: bool,
    pub can_reply: bool,
    pub reactions: Vec<Reaction>,
    /// Whose receipt is here, and since when: the latest first.
    pub read_by: Vec<(String, u64)>,
    /// `None`: the server's own copy.
    pub sending: Option<Sending>,
    pub reply: Option<Quote>,
    pub thread_root: Option<String>,
    pub thread: Option<(u64, Option<Quote>)>,
    /// A warning about who sent it: red or not, and why.
    pub shield: Option<(bool, String)>,
    /// Only emoji, shown large.
    pub jumbo: bool,
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[allow(clippy::large_enum_variant)]
pub enum Kind {
    Message(Message),
    /// A day begins: its midnight.
    Day(u64),
    /// Everything after it is new.
    ReadMarker,
    /// The chat's first message is the next.
    Start,
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub struct Row {
    /// Stays the same from the local echo to the server's copy.
    pub id: String,
    pub kind: Kind,
}

pub type Item = std::rc::Rc<Row>;

impl Row {
    pub fn message(&self) -> Option<&Message> {
        if let Kind::Message(m) = &self.kind { Some(m) } else { None }
    }
}

impl Listed for Row {
    fn id(&self) -> &str {
        &self.id
    }
}

fn bits(all: &[(bool, i64)]) -> i64 {
    all.iter().filter(|(on, _)| *on).map(|(_, bit)| bit).sum()
}

impl Shown for Row {
    const COLUMNS: usize = 34;

    fn put(&self, r: &mut Cells) {
        r.text(&self.id);
        let (kind, ts) = match &self.kind {
            Kind::Message(m) => (0, m.ts),
            Kind::Day(at) => (1, *at),
            Kind::ReadMarker => (2, 0),
            Kind::Start => (3, 0),
        };
        r.int(kind);
        r.int(ts as i64);
        let Some(m) = self.message() else {
            (3..Self::COLUMNS).for_each(|_| r.some(None));
            return;
        };
        let c = &m.content;
        r.int(bits(&[
            (m.own, 1),
            (m.edited, 2),
            (m.editable, 4),
            (m.can_reply, 8),
            (m.jumbo, 16),
            (m.sending.is_some(), 32),
            (m.ambiguous, 64),
            (matches!(c, Content::Notice { update: true, .. }), 128),
            (matches!(c, Content::Media { media, .. } if media.animated), 256),
            (matches!(c, Content::Poll { ended: true, .. }), 512),
            (matches!(c, Content::Call { active: true, .. }), 1024),
            (matches!(m.shield, Some((true, _))), 2048),
        ]));
        r.some(m.event_id.as_deref());
        r.some(m.txn.as_deref());
        r.text(&m.sender);
        r.some(m.name.as_deref());
        r.some(m.avatar.as_deref());
        let (kind, text, html) = match c {
            Content::Text { say, body, html, .. } => (*say as i64, Some(body), html.as_ref()),
            Content::Media { kind, caption, html, .. } => (3 + *kind as i64, caption.as_ref(), html.as_ref()),
            Content::Location { body, geo } => (9, Some(body), Some(geo)),
            Content::Poll { question, .. } => (10, Some(question), None),
            Content::Redacted { reason } => (11, reason.as_ref(), None),
            Content::Unread { cause } => (12, Some(cause), None),
            Content::Notice { text, user, .. } => (13, Some(text), user.as_ref()),
            Content::Call { text, .. } => (14, Some(text), None),
            Content::Unsupported { kind } => (15, Some(kind), None),
        };
        r.int(kind);
        r.some(text.map(String::as_str));
        r.some(html.map(String::as_str));
        match c {
            Content::Media { filename, media, .. } => {
                r.text(filename);
                r.text(&media.source);
                r.some(media.thumbnail.as_deref());
                r.some(media.mimetype.as_deref());
                r.number(media.size);
                r.number(media.width);
                r.number(media.height);
                r.some(media.blurhash.as_deref());
                r.number(media.duration_ms);
            }
            _ => (0..9).for_each(|_| r.some(None)),
        }
        match c {
            Content::Text { mentions, .. } => r.names(mentions),
            Content::Poll { answers, .. } => r.list(answers),
            Content::Media { waveform, .. } if !waveform.is_empty() => r.text(&waveform.iter().map(u64::to_string).collect::<Vec<_>>().join(" ")),
            _ => r.some(None),
        }
        r.number(if let Content::Poll { most, .. } = c { Some(*most) } else { None });
        r.list(&m.reactions);
        r.list(&m.read_by);
        r.one(m.reply.as_ref());
        r.some(m.thread_root.as_deref());
        r.number(m.thread.as_ref().map(|t| t.0));
        r.one(m.thread.as_ref().and_then(|t| t.1.as_ref()));
        let (state, error, progress) = match &m.sending {
            None => (None, None, None),
            Some(Sending::Going(p)) => (Some(0), None, *p),
            Some(Sending::Failed { error, recoverable }) => (Some(1 + u64::from(*recoverable)), Some(error.as_str()), None),
            Some(Sending::Sent) => (Some(3), None, None),
        };
        r.number(state);
        r.some(error);
        r.number(progress.map(|p| p.0));
        r.number(progress.map(|p| p.1));
        r.some(m.shield.as_ref().map(|s| s.1.as_str()));
    }
}

impl Shown for Answer {
    const COLUMNS: usize = 4;
    fn put(&self, r: &mut Cells) {
        r.text(&self.id);
        r.text(&self.text);
        r.int(self.votes as i64);
        r.int(self.mine.into());
    }
}

impl Shown for Reaction {
    const COLUMNS: usize = 3;
    fn put(&self, r: &mut Cells) {
        r.text(&self.key);
        r.int(self.mine.into());
        r.names(&self.senders);
    }
}

impl Shown for (String, u64) {
    const COLUMNS: usize = 2;
    fn put(&self, r: &mut Cells) {
        r.text(&self.0);
        r.int(self.1 as i64);
    }
}

impl Shown for Quote {
    const COLUMNS: usize = 8;
    fn put(&self, r: &mut Cells) {
        r.text(&self.event_id);
        r.int(self.state as i64);
        r.some(self.sender.as_deref());
        r.some(self.name.as_deref());
        r.text(&self.preview);
        r.some(self.thumbnail.as_deref());
        let (w, h) = self.shape.unwrap_or_default();
        r.int(w.into());
        r.int(h.into());
    }
}
