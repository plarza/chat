//! The engine for Swift (the iPhone app and its notification extension), through uniffi.
//!
//! Swift calls from any thread; each call runs on the engine's own thread (`rt::on_engine`), where
//! the clients live. A panic there is an error of the call it was in.

use std::cell::RefCell;
use std::collections::HashMap;
use std::rc::Rc;
use std::sync::Arc;
use std::sync::atomic::{AtomicU64, Ordering};

use crate::client::Client;
use crate::error::Error;
use crate::live::Feed;
use crate::rt::{look_on_engine, on_engine, on_engine_detached};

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

/// Bytes Swift reads where they are, for as long as it holds this.
#[derive(uniffi::Object)]
pub struct Bytes(Arc<Vec<u8>>);

#[uniffi::export]
impl Bytes {
    pub fn address(&self) -> u64 {
        self.0.as_ptr() as u64
    }
    pub fn count(&self) -> u64 {
        self.0.len() as u64
    }
}

impl Bytes {
    pub fn bytes(&self) -> &[u8] {
        &self.0
    }
}

thread_local! {
    static CLIENTS: RefCell<HashMap<u64, Client>> = RefCell::new(HashMap::new());
    static FEEDS: RefCell<HashMap<u64, Rc<Feed>>> = RefCell::new(HashMap::new());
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
    on_engine(move || Box::pin(async move { f(client(id)?).await })).await?.map_err(Into::into)
}

/// The first thing an app does with the engine.
#[uniffi::export]
pub fn start() {
    aza_rt::start("network.aza.chat");
}

/// A blur of a small copy of a picture, to send with it.
#[uniffi::export]
pub fn blurhash(rgba: Vec<u8>, width: u32, height: u32) -> Option<String> {
    crate::blurhash::encode(&rgba, width as usize, height as usize)
}

#[uniffi::export]
pub fn engine_version() -> String {
    crate::version().to_owned()
}

/// Finds a server and how to sign in there: `LoginDetails` as JSON.
#[uniffi::export]
pub async fn discover(server: String) -> Res<String> {
    on_engine(move || Box::pin(async move { crate::discover(&server).await.map(|v| v.to_string()) })).await?.map_err(Into::into)
}

/// The URL to sign in at.
#[uniffi::export]
pub async fn start_oauth(redirect_uri: String, client_uri: String, client_name: String, logo_uri: Option<String>) -> Res<String> {
    on_engine(move || Box::pin(async move { crate::start_oauth(&redirect_uri, &client_uri, &client_name, logo_uri.as_deref()).await })).await?.map_err(Into::into)
}

#[uniffi::export]
pub async fn finish_oauth(callback_url: String) -> Res<()> {
    on_engine(move || Box::pin(async move { crate::finish_oauth(&callback_url).await })).await?.map_err(Into::into)
}

#[uniffi::export]
pub fn abort_oauth() {
    on_engine_detached(crate::abort_oauth);
}

#[uniffi::export]
pub async fn login_password(username: String, password: String, device_name: String) -> Res<()> {
    on_engine(move || Box::pin(async move { crate::login_password(&username, &password, &device_name).await })).await?.map_err(Into::into)
}

/// The user id of a sign-in that finished and waits for its store.
#[uniffi::export]
pub async fn new_session_user() -> Option<String> {
    on_engine(|| Box::pin(async { crate::new_session_user() })).await.ok().flatten()
}

/// Deletes an account's stores: its folder.
#[uniffi::export]
pub async fn delete_stores(dir: String) -> Res<()> {
    on_engine(move || Box::pin(async move { crate::delete_stores(&dir).await })).await?.map_err(Into::into)
}

/// Media bytes and their type.
#[derive(uniffi::Record)]
pub struct MediaData {
    pub data: Arc<Bytes>,
    pub mimetype: Option<String>,
}

/// The same as JavaScript gets it, for the tests: their reader is the web app's.
impl Engine {
    pub async fn list_js(&self, method: String, arg: String) -> Res<Bytes> {
        let id = self.id;
        let out = look_on_engine(move || Box::pin(async move { crate::list(&client(id)?, &method, &arg, true).await })).await??;
        Ok(Bytes(Arc::new(out)))
    }
}

impl Watch {
    pub async fn next_js(&self) -> Res<Option<Bytes>> {
        self.look(true).await
    }

    async fn look(&self, js: bool) -> Res<Option<Bytes>> {
        let id = self.0;
        let next = look_on_engine(move || {
            Box::pin(async move {
                let Some(feed) = FEEDS.with(|f| f.borrow().get(&id).cloned()) else { return Ok(None) };
                feed.next(js).await
            })
        });
        Ok(next.await?.map_err(EngineError::from)?.map(|b| Bytes(Arc::new(b))))
    }
}

/// Something watched. Letting go of it ends it.
#[derive(uniffi::Object)]
pub struct Watch(u64);

#[uniffi::export]
impl Watch {
    /// The next update, once there is one. Nil once the account is closed.
    pub async fn next(&self) -> Res<Option<Arc<Bytes>>> {
        Ok(self.look(false).await?.map(Arc::new))
    }

    /// Ends it now: whoever waits for the next update hears that there is none.
    pub fn end(&self) {
        let id = self.0;
        on_engine_detached(move || {
            if let Some(feed) = FEEDS.with(|f| f.borrow_mut().remove(&id)) {
                feed.end();
            }
        });
    }
}

impl Drop for Watch {
    fn drop(&mut self) {
        self.end();
    }
}

/// A signed-in account: its store open, syncing.
#[derive(uniffi::Object)]
pub struct Engine {
    id: u64,
    pages: crate::store::pages::Reader,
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
            }
        });
    }
}

#[uniffi::export]
impl Engine {
    /// Opens an account's store in `dir` (with its 32-byte `key`): the session in it, or the
    /// sign-in that just finished. `sync`: start syncing (false: a notification's quick look).
    #[uniffi::constructor]
    pub async fn open(dir: String, key: Vec<u8>, sync: bool) -> Res<Arc<Engine>> {
        static NEXT: AtomicU64 = AtomicU64::new(1);
        let id = NEXT.fetch_add(1, Ordering::Relaxed);
        let (user_id, device_id, homeserver, pages) = on_engine(move || {
            Box::pin(async move {
                let c = crate::open(&dir, &key, sync).await?;
                let out = (c.me.clone(), c.device.clone(), c.api.hs.clone(), c.pages.reader.clone());
                CLIENTS.with(|m| m.borrow_mut().insert(id, c));
                Ok::<_, Error>(out)
            })
        })
        .await??;
        Ok(Arc::new(Engine { id, pages, user_id, device_id, homeserver }))
    }

    /// A chat's pages before `below` (`store::pages`), or of those only some. Read at once, on this thread's
    /// time and not the engine's, as are the three after it: for the frame being drawn.
    pub fn page_table(&self, room: String, below: i64, only: Option<Vec<i64>>) -> Res<Arc<Bytes>> {
        Ok(Arc::new(Bytes(Arc::new(self.pages.table(room, below, only, false).wait().map_err(Error::from)?))))
    }

    pub fn pages(&self, room: String, at: Vec<i64>) -> Res<Arc<Bytes>> {
        Ok(Arc::new(Bytes(Arc::new(self.pages.pages(room, at, false).wait().map_err(Error::from)?))))
    }

    /// The page an event is in, or a moment.
    pub fn find_page(&self, room: String, event: Option<String>, ts: u64) -> Res<Option<i64>> {
        Ok(self.pages.find(room, event, ts).wait().map_err(Error::from)?)
    }

    /// A picture small, by the source a message names, if it's on the device.
    pub fn preview(&self, source: String) -> Res<Option<Vec<u8>>> {
        Ok(self.pages.preview(&source).wait().map_err(Error::from)?)
    }

    /// How tall pages turned out to be in a look.
    pub fn measured(&self, room: String, look: String, at: Vec<i64>, heights: Vec<f64>) {
        self.pages.measured(room, look, at.into_iter().zip(heights).collect());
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

    /// Any request of the screens', its argument and answer as JSON.
    pub async fn call(&self, method: String, arg: String) -> Res<String> {
        with(self.id, move |c| async move { crate::call(&c, &method, &arg).await }).await
    }

    /// A request whose answer is a list: rows, as an update has them.
    pub async fn list(&self, method: String, arg: String) -> Res<Arc<Bytes>> {
        let id = self.id;
        let out = look_on_engine(move || Box::pin(async move { crate::list(&client(id)?, &method, &arg, false).await })).await??;
        Ok(Arc::new(Bytes(Arc::new(out))))
    }

    /// Watches a topic (`live`).
    pub async fn watch(&self, topic: String) -> Res<Arc<Watch>> {
        static NEXT: AtomicU64 = AtomicU64::new(1);
        let id = NEXT.fetch_add(1, Ordering::Relaxed);
        with(self.id, move |c| async move {
            let feed = Rc::new(Feed::open(&c, &topic)?);
            FEEDS.with(|f| f.borrow_mut().insert(id, feed));
            Ok(Arc::new(Watch(id)))
        })
        .await
    }

    /// Media bytes: a thumbnail (with `width` and `height`) or the whole file.
    pub async fn media(&self, source: String, width: Option<u32>, height: Option<u32>, animated: bool, reload: bool) -> Res<MediaData> {
        with(self.id, move |c| async move {
            let size = width.zip(height).map(|(w, h)| (w, h, animated));
            let (bytes, mimetype) = crate::media(&c, &source, size, reload).await?;
            Ok(MediaData { data: Arc::new(Bytes(bytes)), mimetype })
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
        let _ = on_engine(move || {
            Box::pin(async move {
                if let Some(c) = CLIENTS.with(|c| c.borrow_mut().remove(&id)) {
                    crate::close(&c);
                    drop(c);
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
        .await?
        .map_err(Into::into)
    }
}

/// Makes a picture small, as the platform does it: JPEG, 256 points at its longest.
#[uniffi::export(with_foreign)]
pub trait Shrinker: Send + Sync {
    fn shrink(&self, picture: Vec<u8>) -> Option<Vec<u8>>;
}

struct Shrinks(Arc<dyn Shrinker>);

impl crate::history::pictures::Shrink for Shrinks {
    fn shrink(&self, bytes: &[u8]) -> Option<Vec<u8>> {
        self.0.shrink(bytes.to_vec())
    }
}

/// Set once, before an engine opens.
#[uniffi::export]
pub fn shrink_with(shrinker: Arc<dyn Shrinker>) {
    crate::history::pictures::shrink_with(Arc::new(Shrinks(shrinker)));
}

/// Which pictures may be fetched ahead now: 0 none, 1 those the server makes small, 2 all.
#[uniffi::export]
pub fn fetch_pictures(allowed: u8) {
    use crate::history::pictures::Allowed;
    crate::history::pictures::allow(match allowed {
        0 => Allowed::Nothing,
        1 => Allowed::Small,
        _ => Allowed::All,
    });
}
