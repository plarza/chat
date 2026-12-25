//! Chat's push gateway: the Matrix Push Gateway API, in front of Apple's push service.
//!
//! The homeserver posts each notification here, and this hands it on to Apple for the phone. The
//! app's pushers ask for event IDs only, so nothing anyone wrote passes through: the phone's
//! notification extension fetches the message and decrypts it itself. Nothing is kept.
//!
//! `APNS_KEY_FILE` (the team's .p8 key), `APNS_KEY_ID`, `APNS_TEAM_ID`; `APNS_TOPIC` (the app's
//! bundle ID); `PUSH_LISTEN`, `PUSH_METRICS`. `APNS_PRODUCTION` and `APNS_SANDBOX` take the place
//! of Apple's addresses, for tests.

use std::process::ExitCode;
use std::time::Duration;

use aza_server::axum::body::Bytes;
use aza_server::axum::extract::State;
use aza_server::axum::http::StatusCode;
use aza_server::axum::response::{IntoResponse, Response};
use aza_server::axum::routing::{any, post};
use aza_server::axum::{Json, Router};
use aza_server::push::{Apns, Key, Outcome, Push};
use aza_server::{Error, Routes, Service, limit};
use serde::Deserialize;
use serde_json::{Value, json};
use tokio::time::Instant;

#[derive(Clone)]
struct Gateway {
    apns: Apns,
    topic: String,
}

#[derive(Deserialize)]
struct Notify {
    notification: Option<Notification>,
}

#[derive(Deserialize)]
struct Notification {
    event_id: Option<String>,
    room_id: Option<String>,
    room_name: Option<String>,
    prio: Option<String>,
    #[serde(default)]
    counts: Counts,
    #[serde(default)]
    devices: Vec<Device>,
}

#[derive(Deserialize, Default)]
struct Counts {
    unread: Option<u64>,
}

#[derive(Deserialize)]
struct Device {
    app_id: String,
    pushkey: String,
    /// When the app last registered it, in seconds.
    pushkey_ts: Option<u64>,
    #[serde(default)]
    tweaks: Tweaks,
}

#[derive(Deserialize, Default)]
struct Tweaks {
    sound: Option<Value>,
}

/// What Apple shows until the extension has the message: a placeholder it replaces. A
/// notification without an event (the count changed, say read on another device) only sets the
/// badge.
fn payload(n: &Notification, d: &Device) -> Value {
    let Some(event) = &n.event_id else { return json!({ "aps": { "badge": n.counts.unread.unwrap_or(0) } }) };
    let mut aps = json!({ "alert": { "title": n.room_name.as_deref().unwrap_or("Chat"), "body": "New message" }, "mutable-content": 1 });
    if d.tweaks.sound.is_some() {
        aps["sound"] = "default".into();
    }
    if let Some(n) = n.counts.unread {
        aps["badge"] = n.into();
    }
    if let Some(room) = &n.room_id {
        aps["thread-id"] = room.as_str().into();
    }
    json!({ "aps": aps, "room_id": n.room_id, "event_id": event })
}

/// How long Apple is asked again before the homeserver hears that it has to.
const PATIENCE: Duration = Duration::from_secs(16);

enum Told {
    Done,
    /// The homeserver should forget this device.
    Gone,
    Later,
}

impl Gateway {
    async fn tell(&self, n: &Notification, d: &Device) -> Told {
        // TestFlight's and the App Store's builds have tokens for Apple's production service, those
        // run from Xcode for its sandbox.
        let sandbox = match d.app_id.as_str() {
            "network.aza.chat.ios" => false,
            "network.aza.chat.ios.dev" => true,
            _ => return Told::Gone,
        };
        if !(64..=200).contains(&d.pushkey.len()) || !d.pushkey.bytes().all(|b| b.is_ascii_hexdigit()) {
            return Told::Gone;
        }
        let mut push = Push::alert(&self.topic, &d.pushkey, payload(n, d));
        if sandbox {
            push = push.sandbox();
        }
        // One that's sent again, because an answer got lost, takes the first one's place. Apple
        // allows 64 bytes, and an event's ID is 44 but in the oldest rooms.
        match &n.event_id {
            Some(id) if id.len() <= 64 => push = push.collapse(id),
            None => push = push.collapse("badge"),
            _ => {}
        }
        if n.event_id.is_none() || n.prio.as_deref() == Some("low") {
            push = push.quiet();
        }
        let until = Instant::now() + PATIENCE;
        loop {
            match self.apns.send(&push).await {
                Outcome::Sent => return Told::Done,
                Outcome::Gone { since } => {
                    // Registered again after Apple saw the app go: it's back.
                    let again = d.pushkey_ts.zip(since).is_some_and(|(at, since)| at.saturating_mul(1000) > since);
                    return if again { Told::Done } else { Told::Gone };
                }
                Outcome::Later(wait) if Instant::now() + wait < until => tokio::time::sleep(wait).await,
                Outcome::Later(_) => return Told::Later,
                Outcome::Refused(why) => {
                    // Ours to put right. The device is told nothing is wrong with it.
                    aza_server::log::warn!("Apple refused a push: {why}");
                    return Told::Done;
                }
            }
        }
    }
}

fn problem(status: StatusCode, code: &str, what: &str) -> Response {
    (status, Json(json!({ "errcode": code, "error": what }))).into_response()
}

async fn notify(State(gateway): State<Gateway>, body: Bytes) -> Response {
    let Ok(all) = serde_json::from_slice::<Value>(&body) else { return problem(StatusCode::BAD_REQUEST, "M_NOT_JSON", "Not JSON") };
    let Ok(Notify { notification: Some(n) }) = serde_json::from_value(all) else { return problem(StatusCode::BAD_REQUEST, "M_BAD_JSON", "No notification") };
    // A homeserver sends one device at a time; a few cost nothing to take one after the other.
    let (mut rejected, mut later) = (vec![], false);
    for d in &n.devices {
        match gateway.tell(&n, d).await {
            Told::Done => {}
            Told::Gone => rejected.push(&d.pushkey),
            Told::Later => later = true,
        }
    }
    if later && rejected.is_empty() {
        return problem(StatusCode::BAD_GATEWAY, "M_UNKNOWN", "Apple can't be reached");
    }
    Json(json!({ "rejected": rejected })).into_response()
}

fn routes(gateway: Gateway) -> Router {
    let refuse = |status, what| any(move || async move { problem(status, "M_UNRECOGNIZED", what) });
    Router::new()
        .route("/_matrix/push/v1/notify", post(notify).fallback_service(refuse(StatusCode::METHOD_NOT_ALLOWED, "POST only")).layer(limit::body(64 << 10)))
        .fallback_service(refuse(StatusCode::NOT_FOUND, "Unrecognized request"))
        .with_state(gateway)
}

fn main() -> ExitCode {
    let var = |name: &str| std::env::var(name).map_err(|_| Error::bad(format!("{name} isn't set")));
    let service = match Service::from_env("chat-push", "PUSH") {
        Ok(s) => s,
        Err(e) => {
            aza_server::error!("{e}");
            return ExitCode::FAILURE;
        }
    };
    service.threads(1).run(async |_up| {
        let key = Key { pem: std::fs::read_to_string(var("APNS_KEY_FILE")?)?, id: var("APNS_KEY_ID")?, team: var("APNS_TEAM_ID")? };
        let apns = match (var("APNS_PRODUCTION"), var("APNS_SANDBOX")) {
            (Ok(production), Ok(sandbox)) => Apns::at(key, &production, &sandbox)?,
            _ => Apns::new(key)?,
        };
        // Its one route is the homeserver's, which has no account to show: nobody signs in here, and
        // nothing is kept or handed out.
        Ok(Routes::public(routes(Gateway { apns, topic: var("APNS_TOPIC").unwrap_or_else(|_| "network.aza.chat".into()) })))
    })
}
