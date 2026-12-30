//! A row of the room list. Stored with its room, under these names, so a start shows the list
//! before anything loads.

use std::collections::BTreeMap;

use serde::{Deserialize, Serialize};

use crate::model::Membership;
use crate::rows::{Cells, Listed, Shown};

#[derive(Clone, Debug, Default, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", default)]
pub struct Person {
    pub user_id: String,
    pub display_name: Option<String>,
    pub avatar_url: Option<String>,
}

/// The latest thing said, in one line.
#[derive(Clone, Debug, Default, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", default)]
pub struct Preview {
    pub sender_id: String,
    pub sender_name: Option<String>,
    pub is_own: bool,
    pub text: String,
    pub ts: u64,
    pub sending: bool,
    /// It couldn't be sent, and waits for you.
    pub failed: bool,
    /// Something that happened in the chat rather than a message.
    pub is_event: bool,
    /// To the chat itself (who joined or left, its name, topic or picture).
    pub update: bool,
    /// A photo's, video's or sticker's picture.
    pub thumb: Option<String>,
    /// Its custom emoji, by shortcode (":box:") to mxc.
    pub emotes: BTreeMap<String, String>,
}

#[derive(Clone, Debug, Default, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct Unread {
    pub messages: u64,
    pub notifications: u64,
    pub mentions: u64,
    pub marked: bool,
}

#[derive(Clone, Debug, Default, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct Call {
    pub active: bool,
    pub participants: Vec<String>,
}

#[derive(Clone, Debug, Default, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", default)]
pub struct Summary {
    pub id: String,
    pub name: String,
    pub avatar_url: Option<String>,
    pub topic: Option<String>,
    pub alias: Option<String>,
    pub is_dm: bool,
    pub is_space: bool,
    pub is_encrypted: bool,
    pub is_public: bool,
    pub is_favourite: bool,
    pub is_low_priority: bool,
    #[serde(with = "membership")]
    pub membership: Membership,
    pub inviter_id: Option<String>,
    pub inviter_name: Option<String>,
    /// Who else is in it, for its name and picture.
    pub heroes: Vec<Person>,
    pub member_count: u64,
    pub unread: Unread,
    /// The chat's own setting, if it has one: `all`, `mentions` or `mute`.
    pub notification_mode: Option<String>,
    pub latest: Option<Preview>,
    /// When `latest` is an update, the message before it.
    pub last_message: Option<Preview>,
    /// Its history is all here and has nothing to show.
    pub empty: bool,
    pub call: Call,
    /// The room that replaces it.
    pub successor: Option<String>,
    /// Pinned events, the oldest pin first.
    pub pinned: Vec<String>,
    /// Who's writing there now, by name; the first few.
    #[serde(skip)]
    pub typing: Vec<String>,
}

mod membership {
    use super::Membership;
    use serde::{Deserialize, Deserializer, Serializer};
    pub fn serialize<S: Serializer>(m: &Membership, s: S) -> Result<S::Ok, S::Error> {
        s.serialize_str(m.as_protocol())
    }
    pub fn deserialize<'de, D: Deserializer<'de>>(d: D) -> Result<Membership, D::Error> {
        let name = String::deserialize(d)?;
        Ok(Membership::ALL.into_iter().find(|m| m.as_protocol() == name).unwrap_or_default())
    }
}

impl Listed for Summary {
    fn id(&self) -> &str {
        &self.id
    }
}

impl Shown for Summary {
    const COLUMNS: usize = 21;

    fn put(&self, r: &mut Cells) {
        r.text(&self.id);
        r.text(&self.name);
        r.some(self.avatar_url.as_deref());
        r.some(self.topic.as_deref());
        r.some(self.alias.as_deref());
        let flags = [
            self.is_dm,
            self.is_space,
            self.is_encrypted,
            self.is_public,
            self.is_favourite,
            self.is_low_priority,
            self.empty,
            self.unread.marked,
            self.call.active,
        ];
        r.int(flags.iter().enumerate().map(|(i, on)| i64::from(*on) << i).sum());
        r.int(self.membership as i64);
        r.some(self.inviter_id.as_deref());
        r.some(self.inviter_name.as_deref());
        r.list(&self.heroes);
        r.int(self.member_count as i64);
        r.int(self.unread.messages as i64);
        r.int(self.unread.notifications as i64);
        r.int(self.unread.mentions as i64);
        r.some(self.notification_mode.as_deref());
        r.some(self.successor.as_deref());
        r.names(&self.pinned);
        r.names(&self.call.participants);
        r.one(self.latest.as_ref());
        r.one(self.last_message.as_ref());
        r.names(&self.typing);
    }
}

impl Shown for Person {
    const COLUMNS: usize = 3;
    fn put(&self, r: &mut Cells) {
        r.text(&self.user_id);
        r.some(self.display_name.as_deref());
        r.some(self.avatar_url.as_deref());
    }
}

impl Shown for Preview {
    const COLUMNS: usize = 7;
    fn put(&self, r: &mut Cells) {
        r.text(&self.sender_id);
        r.some(self.sender_name.as_deref());
        r.text(&self.text);
        r.int(self.ts as i64);
        r.int([self.is_own, self.sending, self.is_event, self.update, self.failed].iter().enumerate().map(|(i, on)| i64::from(*on) << i).sum());
        r.some(self.thumb.as_deref());
        r.list(&self.emotes.iter().map(|(code, mxc)| Emote(code.clone(), mxc.clone())).collect::<Vec<_>>());
    }
}

/// A custom emoji: its shortcode, and its picture.
#[derive(Clone)]
pub struct Emote(pub String, pub String);

impl Shown for Emote {
    const COLUMNS: usize = 2;
    fn put(&self, r: &mut Cells) {
        r.text(&self.0);
        r.text(&self.1);
    }
}
