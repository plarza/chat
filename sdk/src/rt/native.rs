//! The iPhone (any native target), as the engine sees it.
//!
//! The engine runs on one thread of its own: a single-threaded tokio runtime, so its state stays
//! in `Rc`s as in the browser. Calls from Swift arrive from any thread and are run there
//! (`on_engine`). HTTP is reqwest over rustls; the store is SQLite, written off the engine thread.

use std::cell::RefCell;
use std::collections::HashMap;
use std::future::Future;
use std::path::Path;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex, OnceLock};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use futures_util::future::{AbortHandle, Abortable, LocalBoxFuture};
use rusqlite::{Connection, OptionalExtension, params};
use tokio::sync::mpsc;

use super::{HttpResponse, Key, Op, Progress};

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
                        job();
                    }
                });
            })
            .expect("the engine's thread");
        tx
    })
}

/// Runs `f` on the engine's thread and answers what its future does, from any thread.
pub fn on_engine<T, F>(f: F) -> impl Future<Output = T> + Send + 'static
where
    T: Send + 'static,
    F: FnOnce() -> LocalBoxFuture<'static, T> + Send + 'static,
{
    let (tx, rx) = futures_channel::oneshot::channel();
    let sent = engine().send(Box::new(move || {
        tokio::task::spawn_local(async move {
            let _ = tx.send(f().await);
        });
    }));
    async move {
        if sent.is_err() {
            panic!("the engine's thread is gone");
        }
        rx.await.expect("the engine dropped a call")
    }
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

thread_local! {
    /// What the engine has going (sync, crypto, search), to stop when its account closes.
    static TASKS: RefCell<Vec<tokio::task::AbortHandle>> = const { RefCell::new(Vec::new()) };
}

pub fn spawn<F: Future<Output = ()> + 'static>(f: F) {
    let h = tokio::task::spawn_local(f).abort_handle();
    TASKS.with(|t| {
        let mut t = t.borrow_mut();
        t.retain(|h| !h.is_finished());
        t.push(h);
    });
}

/// Stops everything `spawn` started: an account closing lets go of its stores only once nothing
/// holds it (the app in the background must hold no lock on a file it shares).
pub fn abort_all() {
    for h in TASKS.with(|t| std::mem::take(&mut *t.borrow_mut())) {
        h.abort();
    }
}

#[cfg(target_vendor = "apple")]
fn os_log(level: oslog::Level, m: &str) {
    static LOG: OnceLock<oslog::OsLog> = OnceLock::new();
    LOG.get_or_init(|| oslog::OsLog::new("network.aza.chat", "engine")).with_level(level, m);
}

pub fn info(m: &str) {
    #[cfg(target_vendor = "apple")]
    os_log(oslog::Level::Info, m);
    #[cfg(not(target_vendor = "apple"))]
    eprintln!("{m}");
}

pub fn warn(m: &str) {
    #[cfg(target_vendor = "apple")]
    os_log(oslog::Level::Default, m);
    #[cfg(not(target_vendor = "apple"))]
    eprintln!("{m}");
}

pub fn error(m: &str) {
    #[cfg(target_vendor = "apple")]
    os_log(oslog::Level::Error, m);
    #[cfg(not(target_vendor = "apple"))]
    eprintln!("{m}");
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

async fn request(rb: reqwest::RequestBuilder, key: &str) -> Result<HttpResponse, String> {
    let go = async move {
        let res = rb.send().await.map_err(|e| describe(&e))?;
        let status = res.status().as_u16();
        let headers = HEADERS.iter().filter_map(|n| res.headers().get(*n).and_then(|v| v.to_str().ok()).map(|v| ((*n).to_owned(), v.to_owned()))).collect();
        let body = res.bytes().await.map_err(|e| describe(&e))?.to_vec();
        Ok(HttpResponse { status, headers, body })
    };
    // The key `low` asks the browser to yield to what's on screen; here every request is equal.
    if key.is_empty() || key == "low" {
        return go.await;
    }
    let (handle, reg) = AbortHandle::new_pair();
    let id = next_id();
    let key = key.to_owned();
    ABORTS.with(|a| a.borrow_mut().insert(key.clone(), (id, handle)));
    let out = Abortable::new(go, reg).await;
    ABORTS.with(|a| {
        let mut a = a.borrow_mut();
        if a.get(&key).is_some_and(|(i, _)| *i == id) {
            a.remove(&key);
        }
    });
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

/// The same, abortable with `abort(key)`.
pub async fn http_abortable(method: &str, url: &str, headers: &[(&str, String)], body: Option<&[u8]>, timeout_ms: u64, key: &str) -> Result<HttpResponse, String> {
    let mut rb = builder(method, url, headers, timeout_ms)?;
    if let Some(b) = body {
        rb = rb.body(b.to_vec());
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
pub async fn upload(url: &str, headers: &[(&str, String)], body: &[u8], progress: Progress, timeout_ms: u64, key: &str) -> Result<HttpResponse, String> {
    const CHUNK: usize = 64 * 1024;
    let sent = Arc::new(AtomicU64::new(0));
    let data = bytes::Bytes::copy_from_slice(body);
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
    let out = request(rb, key).await;
    done.store(true, Ordering::Relaxed);
    out
}

// The store

/// An account's database: SQLite, used off the engine thread.
#[derive(Clone)]
pub struct Db(Arc<Mutex<Option<Connection>>>);

/// Where an account's own store is: a file in its folder.
pub fn db_name(prefix: &str) -> String {
    format!("{prefix}/chat.sqlite3")
}

async fn blocking<T: Send + 'static>(db: &Db, f: impl FnOnce(&mut Connection) -> rusqlite::Result<T> + Send + 'static) -> Result<T, String> {
    let db = db.0.clone();
    tokio::task::spawn_blocking(move || {
        let mut g = db.lock().map_err(|_| "The store broke".to_owned())?;
        let c = g.as_mut().ok_or_else(|| "The store is closed".to_owned())?;
        f(c).map_err(|e| e.to_string())
    })
    .await
    .map_err(|e| e.to_string())?
}

fn parts(k: &Key) -> (&str, i64) {
    match k {
        Key::Str(s) => (s.as_str(), 0),
        Key::Ev(r, s) => (r.as_str(), *s),
    }
}

fn table(store: &str) -> Result<&'static str, String> {
    match store {
        "meta" => Ok("meta"),
        "rooms" => Ok("rooms"),
        "events" => Ok("events"),
        "media" => Ok("media"),
        _ => Err(format!("No store {store}")),
    }
}

pub async fn db_open(name: &str, stores: &[&str]) -> Result<Db, String> {
    let path = name.to_owned();
    let stores: Vec<&'static str> = stores.iter().map(|s| table(s)).collect::<Result<_, _>>()?;
    let conn = tokio::task::spawn_blocking(move || -> Result<Connection, String> {
        if let Some(dir) = Path::new(&path).parent() {
            std::fs::create_dir_all(dir).map_err(|e| e.to_string())?;
        }
        let c = Connection::open(&path).map_err(|e| e.to_string())?;
        // Another process (the notification extension) may hold it for a moment.
        c.busy_timeout(Duration::from_secs(5)).map_err(|e| e.to_string())?;
        c.execute_batch("PRAGMA journal_mode = WAL; PRAGMA synchronous = NORMAL; PRAGMA temp_store = MEMORY;").map_err(|e| e.to_string())?;
        for s in stores {
            c.execute_batch(&format!("CREATE TABLE IF NOT EXISTS {s} (a TEXT NOT NULL, b INTEGER NOT NULL, v BLOB NOT NULL, PRIMARY KEY (a, b)) WITHOUT ROWID;")).map_err(|e| e.to_string())?;
        }
        Ok(c)
    })
    .await
    .map_err(|e| e.to_string())??;
    Ok(Db(Arc::new(Mutex::new(Some(conn)))))
}

/// Lets go of the database (its file stays).
pub fn db_close(db: &Db) {
    if let Ok(mut g) = db.0.lock() {
        g.take();
    }
}

pub async fn db_get(db: &Db, store: &str, k: &Key) -> Result<Option<Vec<u8>>, String> {
    let t = table(store)?;
    let (a, b) = parts(k);
    let (a, b) = (a.to_owned(), b);
    blocking(db, move |c| c.prepare_cached(&format!("SELECT v FROM {t} WHERE a = ?1 AND b = ?2"))?.query_row(params![a, b], |r| r.get(0)).optional()).await
}

/// Every value in a store, or within [lower, upper], in key order.
pub async fn db_all(db: &Db, store: &str, range: Option<(&Key, &Key)>) -> Result<Vec<Vec<u8>>, String> {
    let t = table(store)?;
    let range = range.map(|(l, h)| {
        let ((la, lb), (ha, hb)) = (parts(l), parts(h));
        (la.to_owned(), lb, ha.to_owned(), hb)
    });
    blocking(db, move |c| {
        let rows: rusqlite::Result<Vec<Vec<u8>>> = match &range {
            None => c.prepare_cached(&format!("SELECT v FROM {t} ORDER BY a, b"))?.query_map([], |r| r.get(0))?.collect(),
            Some((la, lb, ha, hb)) => c
                .prepare_cached(&format!("SELECT v FROM {t} WHERE (a, b) >= (?1, ?2) AND (a, b) <= (?3, ?4) ORDER BY a, b"))?
                .query_map(params![la, lb, ha, hb], |r| r.get(0))?
                .collect(),
        };
        rows
    })
    .await
}

/// The last `count` values within [lower, upper], newest first.
pub async fn db_last(db: &Db, store: &str, lower: &Key, upper: &Key, count: u32) -> Result<Vec<Vec<u8>>, String> {
    let t = table(store)?;
    let ((la, lb), (ha, hb)) = (parts(lower), parts(upper));
    let (la, ha) = (la.to_owned(), ha.to_owned());
    blocking(db, move |c| {
        c.prepare_cached(&format!("SELECT v FROM {t} WHERE (a, b) >= (?1, ?2) AND (a, b) <= (?3, ?4) ORDER BY a DESC, b DESC LIMIT ?5"))?
            .query_map(params![la, lb, ha, hb, count], |r| r.get(0))?
            .collect()
    })
    .await
}

/// Writes, atomically. `durable` waits for the disk.
pub async fn db_write(db: &Db, ops: Vec<Op>, durable: bool) -> Result<(), String> {
    if ops.is_empty() {
        return Ok(());
    }
    let ops = ops
        .into_iter()
        .map(|op| -> Result<_, String> {
            Ok(match op {
                Op::Put(s, k, v) => {
                    let (a, b) = parts(&k);
                    (table(s)?, 0u8, a.to_owned(), b, String::new(), 0, v)
                }
                Op::Delete(s, k) => {
                    let (a, b) = parts(&k);
                    (table(s)?, 1, a.to_owned(), b, String::new(), 0, Vec::new())
                }
                Op::DeleteRange(s, l, h) => {
                    let ((la, lb), (ha, hb)) = (parts(&l), parts(&h));
                    (table(s)?, 2, la.to_owned(), lb, ha.to_owned(), hb, Vec::new())
                }
            })
        })
        .collect::<Result<Vec<_>, String>>()?;
    blocking(db, move |c| {
        if durable {
            c.execute_batch("PRAGMA synchronous = FULL")?;
        }
        let tx = c.transaction()?;
        for (t, kind, a, b, ha, hb, v) in ops {
            match kind {
                0 => tx.prepare_cached(&format!("INSERT OR REPLACE INTO {t} (a, b, v) VALUES (?1, ?2, ?3)"))?.execute(params![a, b, v])?,
                1 => tx.prepare_cached(&format!("DELETE FROM {t} WHERE a = ?1 AND b = ?2"))?.execute(params![a, b])?,
                _ => tx.prepare_cached(&format!("DELETE FROM {t} WHERE (a, b) >= (?1, ?2) AND (a, b) <= (?3, ?4)"))?.execute(params![a, b, ha, hb])?,
            };
        }
        tx.commit()?;
        if durable {
            c.execute_batch("PRAGMA synchronous = NORMAL")?;
        }
        Ok(())
    })
    .await
}

/// The account's crypto store, in its folder: with its key, or the passphrase of the previous
/// engine's (matrix-rust-sdk's, whose store this is).
pub async fn crypto_store(prefix: &str, store_key: &[u8; 32], passphrase: Option<&str>) -> Result<Arc<matrix_sdk_crypto::store::DynCryptoStore>, String> {
    let s = match passphrase {
        Some(p) => matrix_sdk_sqlite::SqliteCryptoStore::open(prefix, Some(p)).await,
        None => matrix_sdk_sqlite::SqliteCryptoStore::open_with_key(prefix, Some(&store_key[..])).await,
    }
    .map_err(|e| e.to_string())?;
    Ok(matrix_sdk_crypto::store::IntoCryptoStore::into_crypto_store(s))
}

/// A lock on a file, held until it's dropped: for a step another process must not take at the
/// same time (refreshing the tokens both use).
pub struct FileLock(#[allow(dead_code)] std::fs::File);

pub async fn lock_file(path: &str) -> Result<FileLock, String> {
    let path = path.to_owned();
    tokio::task::spawn_blocking(move || {
        let f = std::fs::OpenOptions::new().create(true).truncate(false).write(true).open(&path).map_err(|e| e.to_string())?;
        f.lock().map_err(|e| e.to_string())?;
        Ok(FileLock(f))
    })
    .await
    .map_err(|e| e.to_string())?
}

/// Deletes an account's stores: its folder.
pub async fn delete_account(prefix: &str) -> Result<(), String> {
    match std::fs::remove_dir_all(prefix) {
        Err(e) if e.kind() != std::io::ErrorKind::NotFound => Err(e.to_string()),
        _ => Ok(()),
    }
}
