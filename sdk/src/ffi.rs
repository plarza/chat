//! The engine for Swift (the iPhone app and its notification extension), through uniffi.
//!
//! Swift calls from any thread; each call runs on the engine's own thread (`rt::on_engine`), where
//! the clients live. What the UI watches arrives at the `Listener`, on the engine's thread, in
//! order.

use std::cell::RefCell;
use std::collections::HashMap;
use std::sync::Arc;
use std::sync::atomic::{AtomicU64, Ordering};

use crate::client::Client;
use crate::error::Error;
use crate::rt::{on_engine, on_engine_detached};

/// What went wrong, as the web app's errors carry it.
#[derive(Debug, thiserror::Error, uniffi::Error)]
pub enum EngineError {
    #[error("{message}")]
    Failed {
        message: String,
        /// The server's Matrix error code (`M_FORBIDDEN`).
        errcode: Option<String>,
        /// The HTTP status the server answered.
        status: Option<u16>,
        /// The server's answer, as JSON.
        body: Option<String>,
        /// No answer came: offline, or timed out.
        network: bool,
    },
}

impl From<Error> for EngineError {
    fn from(e: Error) -> Self {
        let body = match &e {
            Error::Server { body, .. } => serde_json::to_string(body).ok(),
            _ => None,
        };
        EngineError::Failed { message: e.to_string(), errcode: e.errcode().map(str::to_owned), status: e.status(), body, network: matches!(e, Error::Network(_)) }
    }
}

type Res<T> = Result<T, EngineError>;

/// Where everything the UI watches arrives: `kind` is `snapshot`, `delta` or `event`, as on the web.
#[uniffi::export(with_foreign)]
pub trait Listener: Send + Sync {
    fn emit(&self, topic: String, kind: String, payload: String);
}

thread_local! {
    static CLIENTS: RefCell<HashMap<u64, Client>> = RefCell::new(HashMap::new());
}

fn client(id: u64) -> Result<Client, Error> {
    CLIENTS.with(|c| c.borrow().get(&id).cloned()).ok_or_else(|| Error::invalid("The account is closed"))
}

/// Runs `f` on the engine's thread with the client.
async fn with<T, F, Fut>(id: u64, f: F) -> Res<T>
where
    T: Send + 'static,
    F: FnOnce(Client) -> Fut + Send + 'static,
    Fut: std::future::Future<Output = Result<T, Error>> + 'static,
{
    on_engine(move || Box::pin(async move { f(client(id)?).await })).await.map_err(Into::into)
}

#[uniffi::export]
pub fn engine_version() -> String {
    crate::version().to_owned()
}

/// Finds a server and how to sign in there: `LoginDetails` as JSON.
#[uniffi::export]
pub async fn discover(server: String) -> Res<String> {
    on_engine(move || Box::pin(async move { crate::discover(&server).await.map(|v| v.to_string()) })).await.map_err(Into::into)
}

/// The URL to sign in at.
#[uniffi::export]
pub async fn start_oauth(redirect_uri: String, client_uri: String, client_name: String, logo_uri: Option<String>) -> Res<String> {
    on_engine(move || Box::pin(async move { crate::start_oauth(&redirect_uri, &client_uri, &client_name, logo_uri.as_deref()).await })).await.map_err(Into::into)
}

#[uniffi::export]
pub async fn finish_oauth(callback_url: String) -> Res<()> {
    on_engine(move || Box::pin(async move { crate::finish_oauth(&callback_url).await })).await.map_err(Into::into)
}

#[uniffi::export]
pub fn abort_oauth() {
    on_engine_detached(crate::abort_oauth);
}

#[uniffi::export]
pub async fn login_password(username: String, password: String, device_name: String) -> Res<()> {
    on_engine(move || Box::pin(async move { crate::login_password(&username, &password, &device_name).await })).await.map_err(Into::into)
}

/// Takes over the session matrix-rust-sdk kept (its session record, as JSON): the same device,
/// whose keys stay in its crypto store, opened with its passphrase.
#[uniffi::export]
pub async fn adopt_session(old: String) -> Res<()> {
    on_engine(move || Box::pin(async move { crate::adopt_session(&old).await })).await.map_err(Into::into)
}

/// The user id of a sign-in that finished and waits for its store.
#[uniffi::export]
pub async fn new_session_user() -> Option<String> {
    on_engine(|| Box::pin(async { crate::new_session_user() })).await
}

/// Deletes an account's stores: its folder.
#[uniffi::export]
pub async fn delete_stores(dir: String) -> Res<()> {
    on_engine(move || Box::pin(async move { crate::delete_stores(&dir).await })).await.map_err(Into::into)
}

/// Media bytes and their type.
#[derive(uniffi::Record)]
pub struct MediaData {
    pub data: Vec<u8>,
    pub mimetype: Option<String>,
}

/// A signed-in account: its store open, syncing.
#[derive(uniffi::Object)]
pub struct Engine {
    id: u64,
    user_id: String,
    device_id: String,
    homeserver: String,
}

impl Drop for Engine {
    fn drop(&mut self) {
        let id = self.id;
        on_engine_detached(move || {
            if let Some(c) = CLIENTS.with(|c| c.borrow_mut().remove(&id)) {
                crate::close(&c);
                drop(c);
                crate::rt::abort_all();
            }
        });
    }
}

#[uniffi::export]
impl Engine {
    /// Opens an account's store in `dir` (with its 32-byte `key`): the session in it, or the
    /// sign-in that just finished. `sync`: start syncing (false: a notification's quick look).
    /// `passphrase`: the crypto store of a session taken over from matrix-rust-sdk.
    #[uniffi::constructor]
    pub async fn open(dir: String, key: Vec<u8>, passphrase: Option<String>, sync: bool, listener: Arc<dyn Listener>) -> Res<Arc<Engine>> {
        static NEXT: AtomicU64 = AtomicU64::new(1);
        let id = NEXT.fetch_add(1, Ordering::Relaxed);
        let (user_id, device_id, homeserver) = on_engine(move || {
            Box::pin(async move {
                let emitter: crate::rt::Emitter = Box::new(move |topic: &str, kind: &str, payload: &str| listener.emit(topic.to_owned(), kind.to_owned(), payload.to_owned()));
                let c = crate::open(&dir, &key, passphrase.as_deref(), emitter, sync).await?;
                let out = (c.me.clone(), c.device.clone(), c.api.hs.clone());
                CLIENTS.with(|m| m.borrow_mut().insert(id, c));
                Ok::<_, Error>(out)
            })
        })
        .await?;
        Ok(Arc::new(Engine { id, user_id, device_id, homeserver }))
    }

    pub fn user_id(&self) -> String {
        self.user_id.clone()
    }

    pub fn device_id(&self) -> String {
        self.device_id.clone()
    }

    pub fn homeserver(&self) -> String {
        self.homeserver.clone()
    }

    /// Any request of the UI's (protocol.ts `Api`), its argument and answer as JSON.
    pub async fn call(&self, method: String, arg: String) -> Res<String> {
        with(self.id, move |c| async move { crate::call(&c, &method, &arg).await }).await
    }

    /// A topic's first subscriber arrived (`timeline:…`, `typing:…`): start it.
    pub async fn subscribe(&self, topic: String) -> Res<()> {
        with(self.id, move |c| async move { crate::ops::subscribe(&c, &topic).await }).await
    }

    /// A topic's last subscriber left.
    pub fn unsubscribe(&self, topic: String) {
        let id = self.id;
        on_engine_detached(move || {
            if let Ok(c) = client(id) {
                crate::ops::unsubscribe(&c, &topic);
            }
        });
    }

    /// Media bytes: a thumbnail (with `width` and `height`) or the whole file.
    pub async fn media(&self, source: String, width: Option<u32>, height: Option<u32>, animated: bool) -> Res<MediaData> {
        with(self.id, move |c| async move {
            let size = width.zip(height).map(|(w, h)| (w, h, animated));
            let (bytes, mimetype) = crate::media(&c, &source, size).await?;
            Ok(MediaData { data: bytes.as_ref().clone(), mimetype })
        })
        .await
    }

    /// Uploads bytes to the media repository: the `mxc://` URI.
    pub async fn upload_media(&self, data: Vec<u8>, mimetype: String) -> Res<String> {
        with(self.id, move |c| async move { crate::media::upload_bytes(&c, &data, &mimetype, None, None).await }).await
    }

    /// Sends a file (`args` as `OutgoingAttachment` without its bytes).
    pub async fn send_attachment(&self, args: String, data: Vec<u8>, thumbnail: Option<Vec<u8>>) -> Res<()> {
        with(self.id, move |c| async move {
            let a: serde_json::Value = serde_json::from_str(&args)?;
            crate::ops::send_attachment(&c, a, data, thumbnail).await
        })
        .await
    }

    /// Wakes sync: the network came back, or the app came to the front.
    pub fn wake(&self) {
        let id = self.id;
        on_engine_detached(move || {
            if let Ok(c) = client(id) {
                crate::wake(&c);
            }
        });
    }

    /// Stops syncing and lets go of the store (the app went to the background): everything the
    /// account had going stops, and its stores close as the last of it lets go. Answers once
    /// they have.
    pub async fn close(&self) {
        let id = self.id;
        on_engine(move || {
            Box::pin(async move {
                if let Some(c) = CLIENTS.with(|c| c.borrow_mut().remove(&id)) {
                    crate::close(&c);
                    drop(c);
                    crate::rt::abort_all();
                    // Aborted tasks drop what they held on the next turn.
                    tokio::task::yield_now().await;
                }
            })
        })
        .await;
    }

    /// Signs out: tells the server, and deletes this account's stores in `dir`.
    pub async fn logout(&self, dir: String) -> Res<()> {
        let id = self.id;
        on_engine(move || {
            Box::pin(async move {
                let c = client(id)?;
                CLIENTS.with(|m| m.borrow_mut().remove(&id));
                crate::logout(&c, &dir).await
            })
        })
        .await
        .map_err(Into::into)
    }
}
