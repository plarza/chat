//! Chat's Matrix engine, for the browser (wasm, `web`) and the iPhone (native, `ffi`).
//!
//! Signing in happens before there's a client (`discover`, `start_oauth`/`finish_oauth` or
//! `login_password`); `open` then opens the account's store and starts syncing. From there every
//! request of the UI is `call(method, json)`, and everything the UI watches arrives through the
//! emitter as `(topic, kind, json)`. The two bindings are thin: everything is here and below.

#![allow(clippy::too_many_arguments)]

mod api;
mod auth;
mod client;
mod crypto;
mod error;
mod history;
mod markdown;
mod media;
mod migrate;
mod model;
mod optimistic;
mod notification;
mod ops;
mod room;
mod rt;
mod search;
mod store;
mod sync;
mod timeline;

#[cfg(not(target_arch = "wasm32"))]
pub mod ffi;
#[cfg(target_arch = "wasm32")]
mod web;

#[cfg(not(target_arch = "wasm32"))]
uniffi::setup_scaffolding!();

use std::cell::{Cell, RefCell};
use std::collections::{BTreeMap, BTreeSet, HashMap};
use std::rc::Rc;

use serde_json::{Value, json};

use crate::api::{Api, Session};
use crate::client::{Client, Inner, RoomState, Status};
use crate::error::{Error, Result};
use crate::store::{Batch, Store};

thread_local! {
    static SERVER: RefCell<Option<auth::Server>> = const { RefCell::new(None) };
    static OAUTH: RefCell<Option<auth::PendingOAuth>> = const { RefCell::new(None) };
    static SIGNED_IN: RefCell<Option<Session>> = const { RefCell::new(None) };
}

pub fn version() -> &'static str {
    env!("CARGO_PKG_VERSION")
}

/// Finds a server and how to sign in there.
pub async fn discover(server: &str) -> Result<Value> {
    let s = auth::discover(server).await?;
    let details = json!({
        "homeserver": s.homeserver,
        "supportsOAuth": s.oauth.is_some(),
        "supportsPassword": s.password,
        "slidingSync": s.sliding_sync,
    });
    SERVER.with(|x| *x.borrow_mut() = Some(s));
    OAUTH.with(|x| *x.borrow_mut() = None);
    Ok(details)
}

fn server() -> Result<auth::Server> {
    SERVER.with(|x| x.borrow().clone()).ok_or_else(|| Error::invalid("Pick a server first"))
}

/// The URL to sign in at.
pub async fn start_oauth(redirect_uri: &str, client_uri: &str, client_name: &str, logo_uri: Option<&str>) -> Result<String> {
    let s = server()?;
    let (url, pending) = auth::start_oauth(&s, redirect_uri, client_uri, client_name, logo_uri).await?;
    OAUTH.with(|x| *x.borrow_mut() = Some(pending));
    Ok(url)
}

pub async fn finish_oauth(callback: &str) -> Result<()> {
    let s = server()?;
    let pending = OAUTH.with(|x| x.borrow().clone()).ok_or_else(|| Error::invalid("No sign-in in progress"))?;
    let session = auth::finish_oauth(&s, &pending, callback).await?;
    OAUTH.with(|x| *x.borrow_mut() = None);
    signed_in(&s, session)
}

pub fn abort_oauth() {
    OAUTH.with(|x| *x.borrow_mut() = None);
}

pub async fn login_password(username: &str, password: &str, device_name: &str) -> Result<()> {
    let s = server()?;
    let session = auth::login_password(&s, username, password, device_name).await?;
    signed_in(&s, session)
}

fn signed_in(s: &auth::Server, session: Session) -> Result<()> {
    if !s.sliding_sync {
        return Err(Error::invalid("This server doesn't support sliding sync"));
    }
    SIGNED_IN.with(|x| *x.borrow_mut() = Some(session));
    Ok(())
}

/// Takes over a session the previous engine (matrix-rust-sdk) kept: the same device, whose
/// keys stay in its crypto store. `old` is its session record, as JSON.
pub async fn adopt_session(old: &str) -> Result<()> {
    let v: Value = serde_json::from_str(old)?;
    let hs = v["homeserverUrl"].as_str().ok_or_else(|| Error::invalid("No homeserver"))?.trim_end_matches('/').to_owned();
    let mut session = Session {
        homeserver: hs.clone(),
        user_id: v["userId"].as_str().unwrap_or_default().to_owned(),
        device_id: v["deviceId"].as_str().unwrap_or_default().to_owned(),
        access_token: v["accessToken"].as_str().unwrap_or_default().to_owned(),
        refresh_token: v["refreshToken"].as_str().map(str::to_owned),
        expires_at: None,
        oauth: None,
    };
    let client_id = v["oauthData"].as_str().or(v["oidcData"].as_str()).and_then(|d| serde_json::from_str::<Value>(d).ok()).and_then(|d| d["client_id"].as_str().map(str::to_owned));
    if let Some(client_id) = client_id {
        let server = auth::discover(&hs).await?;
        let meta = server.oauth.ok_or_else(|| Error::invalid("The server no longer offers OAuth"))?;
        session.oauth = Some(api::OAuthSession {
            issuer: meta["issuer"].as_str().unwrap_or_default().to_owned(),
            client_id,
            token_endpoint: meta["token_endpoint"].as_str().unwrap_or_default().to_owned(),
            revocation_endpoint: meta["revocation_endpoint"].as_str().map(str::to_owned),
            account_management_uri: meta["account_management_uri"].as_str().map(str::to_owned),
        });
    }
    SIGNED_IN.with(|x| *x.borrow_mut() = Some(session));
    Ok(())
}

/// The account's user id, of a sign-in that finished and waits for its store.
pub fn new_session_user() -> Option<String> {
    SIGNED_IN.with(|x| x.borrow().as_ref().map(|s| s.user_id.clone()))
}

/// Deletes an account's stores (its own and the crypto store).
pub async fn delete_stores(prefix: &str) -> Result<()> {
    rt::delete_account(prefix).await.map_err(Error::Store)
}

/// The session is over: the server signed us out, or the token can't be renewed.
pub fn session_ended(c: &Inner, soft: bool) {
    c.stopped.set(true);
    c.set_status("terminated", false, Some(if soft { "Your server signed you out. Sign in again.".into() } else { "Signed out".into() }));
    c.emit("signedOut", "event", &json!({ "soft": soft }).to_string());
}

/// Opens an account: its store (`prefix`, with its 32-byte `key`), the session in it, or the
/// sign-in that just finished. Starts syncing unless `sync` is false (a notification's look).
/// `passphrase`: the crypto store of a session taken over from the previous engine.
pub async fn open(prefix: &str, key: &[u8], passphrase: Option<&str>, emitter: rt::Emitter, sync: bool) -> Result<Client> {
    let key: [u8; 32] = key.try_into().map_err(|_| Error::invalid("The store key must be 32 bytes"))?;
    let carried = migrate::session(prefix, &key).await;
    let store = Store::open(prefix, &key).await?;
    let fresh = SIGNED_IN.with(|x| x.borrow_mut().take());
    let stored = match fresh.is_some() {
        true => None,
        false => store.meta::<Session>("session").await?,
    };
    let session = match (fresh, stored) {
        (_, Some(s)) => s,
        (fresh, None) => {
            let s = fresh.or(carried).ok_or(Error::NotSignedIn)?;
            let mut b = Batch::default();
            b.meta("session", &s)?;
            store.commit(b, true).await?;
            s
        }
    };
    let api = Api::new(session.clone());
    let user = ruma::UserId::parse(session.user_id.as_str()).map_err(|_| Error::invalid("Bad user id"))?;
    let device: ruma::OwnedDeviceId = session.device_id.as_str().into();
    let crypto_store = rt::crypto_store(prefix, &key, passphrase).await.map_err(Error::Store)?;
    let olm = matrix_sdk_crypto::OlmMachineBuilder::new(&user, &device).with_crypto_store(crypto_store).build().await.map_err(Error::from)?;
    let inner = Rc::new(Inner {
        api: api.clone(),
        store,
        olm,
        me: session.user_id.clone(),
        device: session.device_id.clone(),
        rooms: RefCell::new(HashMap::new()),
        account: RefCell::new(BTreeMap::new()),
        sync: RefCell::new(Default::default()),
        status: RefCell::new(Status { sync: "idle", syncing: false, error: None }),
        emitter,
        views: RefCell::new(BTreeMap::new()),
        list: RefCell::new((Vec::new(), HashMap::new())),
        list_loaded: Cell::new(false),
        stopped: Cell::new(false),
        subscribed: RefCell::new(BTreeSet::new()),
        crypto_busy: Cell::new(false),
        crypto_again: Cell::new(false),
        sends: RefCell::new(Default::default()),
        profile: RefCell::new((None, None)),
        backfills: RefCell::new((Vec::new(), BTreeSet::new(), false)),
        fetched: RefCell::new(HashMap::new()),
        fetching: RefCell::new(BTreeSet::new()),
        detached: RefCell::new(HashMap::new()),
        threads: RefCell::new(HashMap::new()),
        encrypting: async_lock::Mutex::new(()),
        verification: RefCell::new(Default::default()),
        qr: RefCell::new(None),
        spaces_json: RefCell::new(None),
        crypto_state: RefCell::new(String::new()),
        history: RefCell::new(Default::default()),
        recovery: RefCell::new(Default::default()),
        watched: RefCell::new(BTreeSet::new()),
        derived: RefCell::new(None),
    });
    // Another process (the iPhone's notification extension) shares this store and session.
    #[cfg(not(target_arch = "wasm32"))]
    {
        let weak = Rc::downgrade(&inner);
        api.share(api::Shared {
            lock: format!("{prefix}/session.lock"),
            stored: Rc::new(move || {
                let weak = weak.clone();
                Box::pin(async move {
                    let c = weak.upgrade()?;
                    c.store.meta::<Session>("session").await.ok().flatten()
                })
            }),
            save: {
                let weak = Rc::downgrade(&inner);
                Rc::new(move |s: Session| {
                    let weak = weak.clone();
                    Box::pin(async move {
                        let Some(c) = weak.upgrade() else { return };
                        let mut b = Batch::default();
                        if b.meta("session", &s).is_ok()
                            && let Err(e) = c.store.commit(b, true).await
                        {
                            rt::error(&format!("[session] couldn't store refreshed tokens: {e}"));
                        }
                    })
                })
            },
        });
    }
    // Tokens refreshed: kept at once (a refresh token is good once).
    let weak = Rc::downgrade(&inner);
    api.on_session(Rc::new(move |s: Session| {
        let Some(c) = weak.upgrade() else { return };
        rt::spawn(async move {
            let mut b = Batch::default();
            if b.meta("session", &s).is_ok() {
                let _ = c.store.commit(b, true).await;
            }
        });
    }));
    if sync {
        restore(&inner).await?;
        start(&inner);
    } else {
        // A quick look (the iPhone's notification extension, with little memory): no rooms
        // loaded until one is asked for.
        if let Some(pos) = inner.store.meta("sync").await? {
            *inner.sync.borrow_mut() = pos;
        }
        if let Some(account) = inner.store.meta::<BTreeMap<String, Value>>("account").await? {
            *inner.account.borrow_mut() = account;
            inner.account_changed();
        }
        inner.stopped.set(true);
    }
    Ok(inner)
}

/// Stops everything and lets go of the store.
pub fn close(c: &Inner) {
    c.stopped.set(true);
    sync::wake();
    c.store.close();
}

/// Wakes sync: the network came back, or the machine woke.
pub fn wake(c: &Client) {
    sync::wake();
    if c.stopped.get() {
        return;
    }
    crypto::pump(c);
}

/// Signs out: tells the server, and deletes this account's stores.
pub async fn logout(c: &Inner, prefix: &str) -> Result<()> {
    c.stopped.set(true);
    sync::wake();
    let session = c.api.session();
    c.api.revoke();
    auth::logout(&session).await;
    c.store.close();
    delete_stores(prefix).await
}

/// Any request of the UI's (protocol.ts `Api`), its argument and answer as JSON.
pub async fn call(c: &Client, method: &str, arg: &str) -> Result<String> {
    let arg: Value = if arg.is_empty() { Value::Null } else { serde_json::from_str(arg)? };
    let v = ops::call(c, method, arg).await?;
    Ok(serde_json::to_string(&v)?)
}

/// Media bytes: a thumbnail (`size`: width, height, animated) or the whole file.
pub async fn media(c: &Client, source: &str, size: Option<(u32, u32, bool)>) -> Result<(Rc<Vec<u8>>, Option<String>)> {
    media::load(c, source, size).await
}

/// What the store holds, shown before the network answers.
async fn restore(c: &Client) -> Result<()> {
    let t = rt::monotonic();
    if let Some(pos) = c.store.meta("sync").await? {
        *c.sync.borrow_mut() = pos;
    }
    if let Some(account) = c.store.meta::<BTreeMap<String, Value>>("account").await? {
        *c.account.borrow_mut() = account;
        c.account_changed();
    }
    if let Some(p) = c.store.meta::<(Option<String>, Option<String>)>("profile").await? {
        *c.profile.borrow_mut() = p;
    }
    let rooms = c.store.rooms().await?;
    let had = !rooms.is_empty();
    {
        let mut map = c.rooms.borrow_mut();
        for r in rooms {
            map.insert(r.id.clone(), RoomState::new(r));
        }
    }
    // A list from last time is the list until sync says otherwise.
    if had {
        c.list_loaded.set(true);
    }
    // Summaries as stored: the list shows without computing anything.
    {
        let rooms = c.rooms.borrow();
        let mut list = c.list.borrow_mut();
        for r in rooms.values() {
            if let Some(s) = &r.rec.summary {
                list.1.insert(r.rec.id.clone(), s.to_string());
            }
        }
    }
    let all: BTreeSet<String> = c.rooms.borrow().keys().cloned().collect();
    c.refresh(&all);
    timeline::send::restore(c).await;
    rt::info(&format!("[engine] {} rooms from the store in {} ms", all.len(), (rt::monotonic() - t).round()));
    Ok(())
}

fn start(c: &Client) {
    c.set_status("running", true, None);
    rt::spawn(sync::run(c.clone()));
    crypto::pump(c);
    crypto::recovery::watch(c);
    history::start(c);
    let c2 = c.clone();
    rt::spawn(async move {
        if let Ok(v) = c2.api.get(&format!("/_matrix/client/v3/profile/{}", api::encode(&c2.me))).await {
            let p = (v["displayname"].as_str().map(str::to_owned), v["avatar_url"].as_str().map(str::to_owned));
            *c2.profile.borrow_mut() = p.clone();
            c2.emit_session();
            let mut b = Batch::default();
            if b.meta("profile", &p).is_ok() {
                let _ = c2.store.commit(b, false).await;
            }
        }
    });
}
