//! Chat's Matrix engine, for the browser.
//!
//! The worker loads this once. Signing in happens before there's a client (`discover`,
//! `startOAuth`/`finishOAuth` or `loginPassword`); `Client.open` then opens the account's store
//! and starts syncing. From there every request of the UI is `call(method, json)`, and
//! everything the UI watches arrives through the `emit(topic, kind, json)` callback.

#![allow(clippy::too_many_arguments)]

pub mod api;
pub mod auth;
pub mod client;
pub mod crypto;
pub mod diff;
pub mod error;
pub mod js;
pub mod media;
pub mod members;
pub mod model;
pub mod ops;
pub mod paginate;
pub mod push;
pub mod recovery;
pub mod relations;
pub mod room;
pub mod search;
pub mod send;
pub mod spaces;
pub mod store;
pub mod sync;
pub mod timeline;
pub mod verify;

use std::cell::{Cell, RefCell};
use std::collections::{BTreeMap, BTreeSet, HashMap};
use std::rc::Rc;

use serde_json::{Value, json};
use wasm_bindgen::prelude::*;

use crate::api::{Api, Session};
use crate::client::{Client as Inner_, Inner, RoomState, Status};
use crate::error::{Error, Result};
use crate::store::{Batch, Store};

thread_local! {
    static SERVER: RefCell<Option<auth::Server>> = const { RefCell::new(None) };
    static OAUTH: RefCell<Option<auth::PendingOAuth>> = const { RefCell::new(None) };
    static SIGNED_IN: RefCell<Option<Session>> = const { RefCell::new(None) };
}

fn js_result<T: serde::Serialize>(r: Result<T>) -> std::result::Result<String, JsValue> {
    match r {
        Ok(v) => serde_json::to_string(&v).map_err(|e| Error::from(e).into()),
        Err(e) => Err(e.into()),
    }
}

pub fn version() -> &'static str {
    env!("CARGO_PKG_VERSION")
}

/// Finds a server and how to sign in there.
#[wasm_bindgen]
pub async fn discover(server: String) -> std::result::Result<String, JsValue> {
    let s = auth::discover(&server).await?;
    let details = json!({
        "homeserver": s.homeserver,
        "supportsOAuth": s.oauth.is_some(),
        "supportsPassword": s.password,
        "slidingSync": s.sliding_sync,
    });
    SERVER.with(|x| *x.borrow_mut() = Some(s));
    OAUTH.with(|x| *x.borrow_mut() = None);
    Ok(details.to_string())
}

fn server() -> Result<auth::Server> {
    SERVER.with(|x| x.borrow().clone()).ok_or_else(|| Error::invalid("Pick a server first"))
}

#[wasm_bindgen(js_name = startOAuth)]
pub async fn start_oauth(redirect_uri: String, client_uri: String, client_name: String, logo_uri: Option<String>) -> std::result::Result<String, JsValue> {
    let s = server()?;
    let (url, pending) = auth::start_oauth(&s, &redirect_uri, &client_uri, &client_name, logo_uri.as_deref()).await?;
    OAUTH.with(|x| *x.borrow_mut() = Some(pending));
    Ok(url)
}

#[wasm_bindgen(js_name = finishOAuth)]
pub async fn finish_oauth(callback: String) -> std::result::Result<(), JsValue> {
    let s = server()?;
    let pending = OAUTH.with(|x| x.borrow().clone()).ok_or_else(|| Error::invalid("No sign-in in progress"))?;
    let session = auth::finish_oauth(&s, &pending, &callback).await?;
    OAUTH.with(|x| *x.borrow_mut() = None);
    signed_in(&s, session)
}

#[wasm_bindgen(js_name = abortOAuth)]
pub fn abort_oauth() {
    OAUTH.with(|x| *x.borrow_mut() = None);
}

#[wasm_bindgen(js_name = loginPassword)]
pub async fn login_password(username: String, password: String, device_name: String) -> std::result::Result<(), JsValue> {
    let s = server()?;
    let session = auth::login_password(&s, &username, &password, &device_name).await?;
    signed_in(&s, session)
}

fn signed_in(s: &auth::Server, session: Session) -> std::result::Result<(), JsValue> {
    if !s.sliding_sync {
        return Err(Error::invalid("This server doesn't support sliding sync").into());
    }
    SIGNED_IN.with(|x| *x.borrow_mut() = Some(session));
    Ok(())
}

/// Takes over a session the previous engine (matrix-rust-sdk) kept: the same device, whose
/// keys stay in its crypto store. `old` is its session record, as JSON.
#[wasm_bindgen(js_name = adoptSession)]
pub async fn adopt_session(old: String) -> std::result::Result<(), JsValue> {
    let v: Value = serde_json::from_str(&old).map_err(Error::from)?;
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

/// Whether a sign-in finished and waits for its store.
#[wasm_bindgen(js_name = hasNewSession)]
pub fn has_new_session() -> bool {
    SIGNED_IN.with(|x| x.borrow().is_some())
}

/// The account's user id, of the sign-in waiting for its store.
#[wasm_bindgen(js_name = newSessionUser)]
pub fn new_session_user() -> Option<String> {
    SIGNED_IN.with(|x| x.borrow().as_ref().map(|s| s.user_id.clone()))
}

/// Deletes an account's stores (its own and the crypto store).
#[wasm_bindgen(js_name = deleteStores)]
pub async fn delete_stores(prefix: String) -> std::result::Result<(), JsValue> {
    Store::delete(&prefix).await?;
    let _ = js::idb_delete(&format!("{prefix}::matrix-sdk-crypto")).await;
    let _ = js::idb_delete(&format!("{prefix}::matrix-sdk-crypto-meta")).await;
    Ok(())
}

/// The session is over: the server signed us out, or the token can't be renewed.
pub fn session_ended(c: &Inner_, soft: bool) {
    c.stopped.set(true);
    c.set_status("terminated", false, Some(if soft { "Your server signed you out. Sign in again.".into() } else { "Signed out".into() }));
    c.emit("signedOut", "event", &json!({ "soft": soft }).to_string());
}

#[wasm_bindgen]
pub struct Client {
    inner: Inner_,
}

#[wasm_bindgen]
impl Client {
    /// Opens an account: its store (`prefix`, with its 32-byte `key`), the session in it, or
    /// the sign-in that just finished. Starts syncing. `emit(topic, kind, json)` is how
    /// everything the UI watches arrives.
    /// `passphrase`: the crypto store of a session taken over from the previous engine.
    pub async fn open(prefix: String, key: Vec<u8>, passphrase: Option<String>, emit: js_sys::Function) -> std::result::Result<Client, JsValue> {
        let key: [u8; 32] = key.try_into().map_err(|_| Error::invalid("The store key must be 32 bytes"))?;
        let store = Store::open(&prefix, &key).await?;
        let fresh = SIGNED_IN.with(|x| x.borrow_mut().take());
        let session = match fresh {
            Some(s) => {
                let mut b = Batch::default();
                b.meta(&store, "session", &s)?;
                store.commit(b, true).await?;
                s
            }
            None => store.meta::<Session>("session").await?.ok_or(Error::NotSignedIn)?,
        };
        let api = Api::new(session.clone());
        let user = ruma::UserId::parse(session.user_id.as_str()).map_err(|_| Error::invalid("Bad user id"))?;
        let device: ruma::OwnedDeviceId = session.device_id.as_str().into();
        let crypto_store = match &passphrase {
            Some(p) => matrix_sdk_indexeddb::IndexeddbCryptoStore::open_with_passphrase(&prefix, p).await,
            None => matrix_sdk_indexeddb::IndexeddbCryptoStore::open_with_key(&prefix, &key).await,
        }
        .map_err(|e| Error::Store(e.to_string()))?;
        let olm = matrix_sdk_crypto::store::IntoCryptoStore::into_crypto_store(crypto_store);
        let olm = matrix_sdk_crypto::OlmMachineBuilder::new(&user, &device).with_crypto_store(olm).build().await.map_err(Error::from)?;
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
            emitter: emit,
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
            searches: RefCell::new(BTreeSet::new()),
            recovery: RefCell::new(Default::default()),
            watched: RefCell::new(BTreeSet::new()),
        });
        // Tokens refreshed: kept at once (a refresh token is good once).
        let weak = Rc::downgrade(&inner);
        api.on_session(Rc::new(move |s: Session| {
            let Some(c) = weak.upgrade() else { return };
            js::spawn(async move {
                let mut b = Batch::default();
                if b.meta(&c.store, "session", &s).is_ok() {
                    let _ = c.store.commit(b, true).await;
                }
            });
        }));
        restore(&inner).await?;
        start(&inner);
        Ok(Client { inner })
    }

    #[wasm_bindgen(js_name = userId)]
    pub fn user_id(&self) -> String {
        self.inner.me.clone()
    }

    #[wasm_bindgen(js_name = deviceId)]
    pub fn device_id(&self) -> String {
        self.inner.device.clone()
    }

    pub fn homeserver(&self) -> String {
        self.inner.api.hs.clone()
    }

    /// Any request of the UI's (protocol.ts `Api`), its argument and answer as JSON.
    pub async fn call(&self, method: String, arg: String) -> std::result::Result<String, JsValue> {
        let arg: Value = if arg.is_empty() { Value::Null } else { serde_json::from_str(&arg).map_err(Error::from)? };
        js_result(ops::call(&self.inner, &method, arg).await)
    }

    /// A topic's first subscriber arrived (`timeline:…`, `typing:…`): start it.
    pub async fn subscribe(&self, topic: String) -> std::result::Result<(), JsValue> {
        ops::subscribe(&self.inner, &topic).await.map_err(Into::into)
    }

    /// A topic's last subscriber left.
    pub fn unsubscribe(&self, topic: String) {
        ops::unsubscribe(&self.inner, &topic);
    }

    /// Media bytes: a thumbnail (with `width`/`height`) or the whole file. Answers
    /// `[bytes, mimetype]`.
    pub async fn media(&self, source: String, width: Option<u32>, height: Option<u32>, animated: Option<bool>) -> std::result::Result<js_sys::Array, JsValue> {
        let size = match (width, height) {
            (Some(w), Some(h)) => Some((w, h, animated.unwrap_or(false))),
            _ => None,
        };
        let (bytes, mime) = media::load(&self.inner, &source, size).await?;
        let out = js_sys::Array::new();
        out.push(&js_sys::Uint8Array::from(bytes.as_slice()));
        out.push(&mime.map(JsValue::from).unwrap_or(JsValue::UNDEFINED));
        Ok(out)
    }

    /// Uploads bytes to the media repository: the `mxc://` URI.
    #[wasm_bindgen(js_name = uploadMedia)]
    pub async fn upload_media(&self, data: Vec<u8>, mimetype: String) -> std::result::Result<String, JsValue> {
        Ok(media::upload_bytes(&self.inner, &data, &mimetype, None, None).await?)
    }

    /// Sends a file (`args` as `OutgoingAttachment` without its bytes).
    #[wasm_bindgen(js_name = sendAttachment)]
    pub async fn send_attachment(&self, args: String, data: Vec<u8>, thumbnail: Option<Vec<u8>>) -> std::result::Result<(), JsValue> {
        let a: Value = serde_json::from_str(&args).map_err(Error::from)?;
        ops::send_attachment(&self.inner, a, data, thumbnail).await.map_err(Into::into)
    }

    /// Wakes sync: the network came back, or the machine woke.
    pub fn wake(&self) {
        sync::wake();
        if self.inner.stopped.get() {
            return;
        }
        crypto::pump(&self.inner);
    }

    /// Stops everything and lets go of the store (another worker takes over).
    pub fn close(&self) {
        self.inner.stopped.set(true);
        sync::wake();
        self.inner.store.close();
    }

    /// Signs out: tells the server, and deletes this account's stores.
    pub async fn logout(&self, prefix: String) -> std::result::Result<(), JsValue> {
        let c = &self.inner;
        c.stopped.set(true);
        sync::wake();
        let session = c.api.session();
        c.api.revoke();
        auth::logout(&session).await;
        c.store.close();
        delete_stores(prefix).await
    }
}

/// What the store holds, shown before the network answers.
async fn restore(c: &Inner_) -> Result<()> {
    let t = js::monotonic();
    if let Some(pos) = c.store.meta("sync").await? {
        *c.sync.borrow_mut() = pos;
    }
    if let Some(account) = c.store.meta::<BTreeMap<String, Value>>("account").await? {
        *c.account.borrow_mut() = account;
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
    send::restore(c).await;
    web_sys::console::info_1(&format!("[engine] {} rooms from the store in {} ms", all.len(), (js::monotonic() - t).round()).into());
    Ok(())
}

fn start(c: &Inner_) {
    c.set_status("running", true, None);
    js::spawn(sync::run(c.clone()));
    crypto::pump(c);
    recovery::watch(c);
    search::read_history(c);
    let c2 = c.clone();
    js::spawn(async move {
        if let Ok(v) = c2.api.get(&format!("/_matrix/client/v3/profile/{}", api::encode(&c2.me))).await {
            let p = (v["displayname"].as_str().map(str::to_owned), v["avatar_url"].as_str().map(str::to_owned));
            *c2.profile.borrow_mut() = p.clone();
            c2.emit_session();
            let mut b = Batch::default();
            if b.meta(&c2.store, "profile", &p).is_ok() {
                let _ = c2.store.commit(b, false).await;
            }
        }
    });
}
