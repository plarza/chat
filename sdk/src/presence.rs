//! Your own presence: online while you use the app, away after five minutes without, offline if you
//! don't share it. Screens say when you're there; this says it to the server, when it differs from
//! what the server was last told, and never more often than a server takes it.

use std::cell::Cell;

use serde_json::json;

use crate::client::Client;
use crate::{api, rt};

const AWAY_AFTER: u64 = 5 * 60_000;
/// Servers take one from you every ten seconds, your other devices' among them.
const APART: u64 = 16_384;

#[derive(Default)]
pub struct State {
    /// When you last did something here; nothing yet, or you left: 0.
    used: Cell<u64>,
    /// You have been here since the engine opened: before that there's nothing to say.
    began: Cell<bool>,
    told: Cell<Option<&'static str>>,
    told_at: Cell<u64>,
    running: Cell<bool>,
}

pub fn active(c: &Client, here: bool) {
    c.presence.used.set(if here { rt::now_ms() } else { 0 });
    c.presence.began.set(c.presence.began.get() || here);
    follow(c);
}

fn wanted(c: &Client) -> &'static str {
    if c.account_data("network.aza.chat.privacy").is_some_and(|p| p["presence"] == false) {
        "offline"
    } else if rt::now_ms() < c.presence.used.get() + AWAY_AFTER {
        "online"
    } else {
        "unavailable"
    }
}

/// Tells the server what changed, and goes on for as long as something will.
pub fn follow(c: &Client) {
    let p = &c.presence;
    // The settings come with the first sync: until then it isn't known whether you share it.
    if !p.began.get() || c.sync.borrow().pos.is_none() || c.stopped.get() {
        return;
    }
    c.runtime.signal("presence");
    if p.running.replace(true) {
        return;
    }
    let c = c.clone();
    c.runtime.clone().spawn(async move {
        loop {
            let want = wanted(&c);
            let next = if c.presence.told.get() != Some(want) {
                let wait = (c.presence.told_at.get() + APART).saturating_sub(rt::now_ms());
                if wait == 0 {
                    c.presence.told_at.set(rt::now_ms());
                    let path = format!("/_matrix/client/v3/presence/{}/status", api::encode(&c.me));
                    let told = c.api.put(&path, &json!({ "presence": want })).await;
                    c.presence.told.set(told.is_ok().then_some(want));
                    continue;
                }
                wait
            } else if want == "online" {
                (c.presence.used.get() + AWAY_AFTER).saturating_sub(rt::now_ms()).max(1)
            } else {
                break;
            };
            c.runtime.rest("presence", next).await;
        }
        c.presence.running.set(false);
    });
}
