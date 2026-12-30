//! The iPhone (any native target), as the engine sees it.
//!
//! The engine runs on one thread of its own: a single-threaded tokio runtime, so its state stays
//! in `Rc`s as in the browser. Calls from C arrive from any thread and are run there
//! (`on_engine_detached`). HTTP is reqwest over rustls; the store has threads of its own.

use std::cell::RefCell;
use std::collections::HashMap;
use std::future::Future;
use std::os::unix::ffi::OsStrExt;
use std::path::Path;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, OnceLock};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use futures_util::future::{AbortHandle, Abortable};
use aza_store::rusqlite;
use tokio::sync::mpsc;

use super::{HttpResponse, Progress};
use crate::error::Error;

/// The headers the engine reads from an answer.
const HEADERS: [&str; 4] = ["content-type", "retry-after", "www-authenticate", "content-disposition"];

type Job = Box<dyn FnOnce() + Send>;

fn engine() -> &'static mpsc::UnboundedSender<Job> {
    static TX: OnceLock<mpsc::UnboundedSender<Job>> = OnceLock::new();
    TX.get_or_init(|| {
        let (tx, mut rx) = mpsc::unbounded_channel::<Job>();
        std::thread::Builder::new()
            .name("chat-engine".into())
            .spawn(move || {
                let rt = tokio::runtime::Builder::new_current_thread().enable_all().build().expect("the engine's runtime");
                let local = tokio::task::LocalSet::new();
                local.block_on(&rt, async move {
                    while let Some(job) = rx.recv().await {
                        // One call that breaks doesn't end the others.
                        let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(job));
                    }
                });
            })
            .expect("the engine's thread");
        tx
    })
}

/// Runs `f` on the engine's thread and answers what its future does, from any thread; an error if it panicked.
#[cfg(test)]
pub fn on_engine<T, F>(f: F) -> impl Future<Output = Result<T, Error>> + Send + 'static
where
    T: Send + 'static,
    F: FnOnce() -> futures_util::future::LocalBoxFuture<'static, T> + Send + 'static,
{
    let (tx, rx) = futures_channel::oneshot::channel();
    on_engine_detached(move || {
        tokio::task::spawn_local(async move {
            let _ = tx.send(f().await);
        });
    });
    async move { rx.await.map_err(|_| Error::Store("Something went wrong in Chat's engine".into())) }
}

/// Runs `f` on the engine's thread, not waiting for it.
pub fn on_engine_detached<F: FnOnce() + Send + 'static>(f: F) {
    let _ = engine().send(Box::new(f));
}

pub fn now_ms() -> u64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_millis() as u64).unwrap_or(0)
}

pub fn monotonic() -> f64 {
    static START: OnceLock<Instant> = OnceLock::new();
    START.get_or_init(Instant::now).elapsed().as_secs_f64() * 1000.0
}

pub async fn sleep(ms: u64) {
    tokio::time::sleep(Duration::from_millis(ms)).await;
}

pub fn spawn<F: Future<Output = ()> + 'static>(f: F) {
    tokio::task::spawn_local(f);
}

/// A timestamp's day where the user is: (year, month from 1, day), and its local midnight.
pub fn local_day(ts: u64) -> (i32, u32, u32, u64) {
    use chrono::{Datelike, Local, TimeZone};
    let d = Local.timestamp_millis_opt(ts as i64).single().unwrap_or_else(Local::now);
    let midnight = d.date_naive().and_hms_opt(0, 0, 0).and_then(|m| Local.from_local_datetime(&m).earliest()).map(|m| m.timestamp_millis() as u64).unwrap_or(ts);
    (d.year(), d.month(), d.day(), midnight)
}

// HTTP

fn client() -> &'static reqwest::Client {
    static C: OnceLock<reqwest::Client> = OnceLock::new();
    C.get_or_init(|| {
        reqwest::Client::builder()
            .connect_timeout(Duration::from_secs(15))
            .pool_idle_timeout(Duration::from_secs(50))
            .tcp_keepalive(Duration::from_secs(30))
            .user_agent(concat!("Chat/", env!("CARGO_PKG_VERSION")))
            .build()
            .expect("an HTTP client")
    })
}

thread_local! {
    static ABORTS: RefCell<HashMap<String, (u64, AbortHandle)>> = RefCell::new(HashMap::new());
}

fn next_id() -> u64 {
    static N: AtomicU64 = AtomicU64::new(1);
    N.fetch_add(1, Ordering::Relaxed)
}

fn describe(e: &reqwest::Error) -> String {
    if e.is_timeout() {
        "Timed out".to_owned()
    } else if e.is_connect() {
        "Can't reach the server".to_owned()
    } else {
        let mut m = e.to_string();
        let mut src = std::error::Error::source(e);
        while let Some(s) = src {
            m = format!("{m}: {s}");
            src = s.source();
        }
        m
    }
}

/// Does something at the end of what it's in, also when that is dropped halfway.
struct After<F: Fn()>(F);

impl<F: Fn()> Drop for After<F> {
    fn drop(&mut self) {
        (self.0)();
    }
}

async fn whole(res: reqwest::Response) -> Result<HttpResponse, String> {
    let status = res.status().as_u16();
    let headers = HEADERS.iter().filter_map(|n| res.headers().get(*n).and_then(|v| v.to_str().ok()).map(|v| ((*n).to_owned(), v.to_owned()))).collect();
    let body = res.bytes().await.map_err(|e| describe(&e))?.into();
    Ok(HttpResponse { status, headers, body })
}

async fn request(rb: reqwest::RequestBuilder, key: &str) -> Result<HttpResponse, String> {
    let go = async move {
        let res = rb.send().await.map_err(|e| describe(&e))?;
        whole(res).await
    };
    // The key `low` asks the browser to yield to what's on screen; here every request is equal.
    if key.is_empty() || key == "low" {
        return go.await;
    }
    let (handle, reg) = AbortHandle::new_pair();
    let id = next_id();
    let key = key.to_owned();
    ABORTS.with(|a| a.borrow_mut().insert(key.clone(), (id, handle)));
    let _forgotten = After(|| {
        ABORTS.with(|a| {
            let mut a = a.borrow_mut();
            if a.get(&key).is_some_and(|(i, _)| *i == id) {
                a.remove(&key);
            }
        });
    });
    let out = Abortable::new(go, reg).await;
    out.unwrap_or_else(|_| Err("Cancelled".to_owned()))
}

fn builder(method: &str, url: &str, headers: &[(&str, String)], timeout_ms: u64) -> Result<reqwest::RequestBuilder, String> {
    let m = reqwest::Method::from_bytes(method.as_bytes()).map_err(|e| e.to_string())?;
    let mut rb = client().request(m, url);
    for (k, v) in headers {
        rb = rb.header(*k, v);
    }
    if timeout_ms > 0 {
        rb = rb.timeout(Duration::from_millis(timeout_ms));
    }
    Ok(rb)
}

/// Sends one request. `Err` only when no answer came (offline, timed out, refused).
pub async fn http(method: &str, url: &str, headers: &[(&str, String)], body: Option<&[u8]>, timeout_ms: u64) -> Result<HttpResponse, String> {
    http_abortable(method, url, headers, body, timeout_ms, "").await
}

/// An answer whose body comes piece by piece.
pub struct Streamed {
    pub status: u16,
    res: reqwest::Response,
}

impl Streamed {
    /// The next of it, or nothing at its end.
    pub async fn next(&mut self) -> Result<Option<Vec<u8>>, String> {
        let piece = tokio::time::timeout(Duration::from_secs(64), self.res.chunk()).await.map_err(|_| "Timed out".to_owned())?;
        Ok(piece.map_err(|e| describe(&e))?.map(|b| b.to_vec()))
    }

    /// The same, not copied.
    pub async fn piece(&mut self) -> Result<Option<bytes::Bytes>, String> {
        let piece = tokio::time::timeout(Duration::from_secs(32), self.res.chunk()).await.map_err(|_| "Timed out".to_owned())?;
        piece.map_err(|e| describe(&e))
    }

    /// How much there is to come, if the server said.
    pub fn length(&self) -> Option<u64> {
        self.res.content_length()
    }

    /// As any other answer.
    pub async fn whole(self) -> Result<HttpResponse, String> {
        whole(self.res).await
    }
}

/// Asks for something and answers as soon as its headers are here.
pub async fn stream_get(url: &str, headers: &[(&str, String)]) -> Result<Streamed, String> {
    let asked = tokio::time::timeout(Duration::from_secs(32), builder("GET", url, headers, 0)?.send()).await.map_err(|_| "Timed out".to_owned())?;
    let res = asked.map_err(|e| describe(&e))?;
    Ok(Streamed { status: res.status().as_u16(), res })
}

/// Sends a request and answers as soon as its headers are here.
pub async fn stream(url: &str, headers: &[(&str, String)], body: &[u8]) -> Result<Streamed, String> {
    let res = builder("POST", url, headers, 0)?.body(body.to_vec()).send().await.map_err(|e| describe(&e))?;
    Ok(Streamed { status: res.status().as_u16(), res })
}

/// The same, abortable with `abort(key)`.
pub async fn http_abortable(method: &str, url: &str, headers: &[(&str, String)], body: Option<&[u8]>, timeout_ms: u64, key: &str) -> Result<HttpResponse, String> {
    let mut rb = builder(method, url, headers, timeout_ms)?;
    if let Some(b) = body {
        // It may hold a password.
        rb = rb.body(bytes::Bytes::from_owner(zeroize::Zeroizing::new(b.to_vec())));
    }
    request(rb, key).await
}

/// Aborts the request (or upload) sent with this key, if it's still going.
pub fn abort(key: &str) {
    if let Some((_, h)) = ABORTS.with(|a| a.borrow_mut().remove(key)) {
        h.abort();
    }
}

/// Uploads `body`, reporting the bytes sent so far; abortable with `abort(key)`.
pub async fn upload(url: &str, headers: &[(&str, String)], body: &crate::media::Blob, progress: Progress, timeout_ms: u64, key: &str) -> Result<HttpResponse, String> {
    const CHUNK: usize = 64 * 1024;
    let sent = Arc::new(AtomicU64::new(0));
    let data = bytes::Bytes::from_owner(body.clone());
    let len = data.len();
    let counter = sent.clone();
    let chunks = futures_util::stream::iter((0..len).step_by(CHUNK).map(move |at| {
        let c = data.slice(at..(at + CHUNK).min(len));
        counter.fetch_add(c.len() as u64, Ordering::Relaxed);
        Ok::<_, std::io::Error>(c)
    }));
    let rb = builder("POST", url, headers, timeout_ms)?.header("content-length", len.to_string()).body(reqwest::Body::wrap_stream(chunks));
    let done = Arc::new(std::sync::atomic::AtomicBool::new(false));
    let (d2, s2) = (done.clone(), sent.clone());
    spawn(async move {
        let mut last = u64::MAX;
        while !d2.load(Ordering::Relaxed) {
            let now = s2.load(Ordering::Relaxed);
            if now != last {
                progress(now);
                last = now;
            }
            sleep(100).await;
        }
    });
    // Nobody reports the progress of an upload that was dropped.
    let _over = After(move || done.store(true, Ordering::Relaxed));
    request(rb, key).await
}

// The stores

/// An account's files, in its folder: its store, and the pictures it has seen.
pub fn store_paths(prefix: &str) -> Result<(String, String), Error> {
    std::fs::create_dir_all(prefix).map_err(|e| Error::Store(e.to_string()))?;
    Ok((format!("{prefix}/chat.db"), format!("{prefix}/media.db")))
}

/// The store of the app before this one, if there is one (`store::old`).
pub async fn old_store(prefix: &str, key: &[u8; 32]) -> Result<Option<rusqlite::Connection>, Error> {
    let path = Path::new(prefix).join("store.sqlite3");
    // Not being able to tell is an error: taken for "no", the account would look signed out.
    if !path.try_exists().map_err(|e| Error::Store(e.to_string()))? {
        return Ok(None);
    }
    let flags = rusqlite::OpenFlags::SQLITE_OPEN_READ_WRITE | rusqlite::OpenFlags::SQLITE_OPEN_NO_MUTEX;
    let open = || {
        let c = rusqlite::Connection::open_with_flags(&path, flags)?;
        c.busy_timeout(Duration::from_secs(5))?;
        super::old_opened(c, key)
    };
    open().map_err(|e| aza_store::Error::from(e).into())
}

pub async fn delete_old_store(prefix: &str) -> Result<(), Error> {
    aza_store::Store::delete(Path::new(prefix).join("store.sqlite3")).map_err(|e| Error::Store(e.to_string()))
}

/// The account's crypto store, in its folder, with its key.
pub async fn crypto_store(prefix: &str, store_key: &[u8; 32]) -> Result<Arc<matrix_sdk_crypto::store::DynCryptoStore>, String> {
    let s = matrix_sdk_sqlite::SqliteCryptoStore::open_with_key(prefix, Some(&store_key[..])).await.map_err(|e| e.to_string())?;
    Ok(matrix_sdk_crypto::store::IntoCryptoStore::into_crypto_store(s))
}

/// A lock on a file, held until it's dropped: for what another process must not do at the same
/// time (refreshing the tokens both use, changing the encryption keys). It goes with the process.
pub struct FileLock(#[allow(dead_code)] std::fs::File);

pub async fn lock_file(path: &str) -> Result<FileLock, String> {
    let f = std::fs::OpenOptions::new().create(true).truncate(false).write(true).open(path).map_err(|e| e.to_string())?;
    // Asked again and again, and not waited for in the system: nothing can take back a thread that waits there, and it would hold the file
    // open after the account has closed.
    let mut wait = 1;
    loop {
        match f.try_lock() {
            Ok(()) => return Ok(FileLock(f)),
            Err(std::fs::TryLockError::WouldBlock) => sleep(wait).await,
            Err(std::fs::TryLockError::Error(e)) => return Err(e.to_string()),
        }
        wait = (wait * 2).min(32);
    }
}

/// Whether this process has a file open in that folder.
fn holds(folder: &Path) -> bool {
    #[cfg(target_vendor = "apple")]
    {
        // SAFETY: a number, asked for.
        let most = unsafe { libc::getdtablesize() };
        let mut path = [0u8; libc::PATH_MAX as usize];
        // The lowest number that is free is always the next one: a long row of closed ones is the end, wherever the limit is.
        let mut closed = 0;
        for fd in 0..most {
            // SAFETY: room for the longest path there is; an fd that isn't open is an error.
            if unsafe { libc::fcntl(fd, libc::F_GETPATH, path.as_mut_ptr()) } != 0 {
                // A socket has no path, and is open.
                closed = if unsafe { libc::fcntl(fd, libc::F_GETFD) } < 0 { closed + 1 } else { 0 };
                if closed == 1024 {
                    break;
                }
                continue;
            }
            closed = 0;
            let end = path.iter().position(|b| *b == 0).unwrap_or(0);
            if Path::new(std::ffi::OsStr::from_bytes(&path[..end])).starts_with(folder) {
                return true;
            }
        }
        false
    }
    #[cfg(not(target_vendor = "apple"))]
    std::fs::read_dir("/proc/self/fd").is_ok_and(|all| all.flatten().any(|f| std::fs::read_link(f.path()).is_ok_and(|p| p.starts_with(folder))))
}

/// Waits until this process has no file open in an account's folder: SQLite's connections are closed by threads of their own, a moment after
/// they're let go of, and iOS ends an app that sleeps with one open. A second at most.
pub async fn let_go(prefix: &str) {
    let Ok(folder) = std::fs::canonicalize(prefix) else { return };
    for n in 0..10 {
        if !holds(&folder) {
            return;
        }
        sleep(1 << n).await;
    }
    aza_rt::error!("files of a closed account are open");
}

/// The same, or nothing if another process has it.
pub fn try_lock_file(path: &str) -> Option<FileLock> {
    let f = std::fs::OpenOptions::new().create(true).truncate(false).write(true).open(path).ok()?;
    f.try_lock().ok()?;
    Some(FileLock(f))
}

/// Deletes an account's stores: its folder.
pub async fn delete_account(prefix: &str) -> Result<(), String> {
    match std::fs::remove_dir_all(prefix) {
        Err(e) if e.kind() != std::io::ErrorKind::NotFound => Err(e.to_string()),
        _ => Ok(()),
    }
}

