//! The browser, as the engine sees it: fetch, IndexedDB, timers, the clock and the console.
//!
//! Each is a few lines of JavaScript that answer with a promise, so Rust awaits plain values and
//! never holds a JS callback across an await. Everything here works in a SharedWorker and in a
//! dedicated one alike.

use js_sys::{Array, Promise, Uint8Array};
use wasm_bindgen::prelude::*;
use wasm_bindgen_futures::JsFuture;

use super::{HttpResponse, Progress};

#[wasm_bindgen(inline_js = r#"
export function now() { return Date.now(); }
export function monotonic() { return performance.now(); }
export function sleep(ms) {
	if (!ms && globalThis.scheduler?.yield) return globalThis.scheduler.yield();
	return new Promise((r) => setTimeout(r, ms));
}
export function background() {
	if (globalThis.scheduler?.postTask) return globalThis.scheduler.postTask(() => {}, {priority: 'background'});
	return sleep(1);
}

// One request. Never throws for an HTTP status: only when no answer came at all.
const aborts = new Map();
export function abort(key) { aborts.get(key)?.abort(); }
export async function http(method, url, headers, body, timeoutMs, abortKey) {
	const init = { method, headers, cache: 'no-store', credentials: 'omit', redirect: 'follow' };
	if (body !== undefined) init.body = body;
	// Background work yields the browser's connections to what's on screen.
	if (abortKey === 'low') { init.priority = 'low'; abortKey = ''; }
	const signals = [];
	if (timeoutMs > 0) signals.push(AbortSignal.timeout(timeoutMs));
	let mine;
	if (abortKey) {
		mine = new AbortController();
		aborts.set(abortKey, mine);
		signals.push(mine.signal);
	}
	if (signals.length) init.signal = signals.length === 1 ? signals[0] : AbortSignal.any(signals);
	let res;
	try {
		res = await fetch(url, init);
	} finally {
		if (abortKey && aborts.get(abortKey) === mine) aborts.delete(abortKey);
	}
	const bytes = new Uint8Array(await res.arrayBuffer());
	const h = [];
	for (const name of ['content-type', 'retry-after', 'www-authenticate', 'content-disposition']) {
		const v = res.headers.get(name);
		if (v !== null) h.push(name, v);
	}
	return [res.status, h, bytes];
}

// An upload, with progress (fetch can't report it), abortable with its key.
export function upload(url, headers, body, onProgress, timeoutMs, abortKey) {
	return new Promise((resolve, reject) => {
		const x = new XMLHttpRequest();
		x.open('POST', url);
		for (let i = 0; i < headers.length; i += 2) x.setRequestHeader(headers[i], headers[i + 1]);
		x.responseType = 'arraybuffer';
		x.timeout = timeoutMs;
		x.upload.onprogress = (e) => onProgress(e.loaded, e.total);
		x.onload = () => resolve([x.status, [], new Uint8Array(x.response ?? new ArrayBuffer(0))]);
		x.onerror = () => reject(new Error('Network error'));
		x.ontimeout = () => reject(new Error('Timed out'));
		x.onabort = () => reject(new Error('Cancelled'));
		x.send(body);
		aborts.set(abortKey, x);
	}).finally(() => aborts.delete(abortKey));
}

// Deletes an IndexedDB database (the crypto store's, on sign-out).
export function idbDelete(name) {
	return new Promise((resolve, reject) => {
		const r = indexedDB.deleteDatabase(name);
		r.onsuccess = () => resolve();
		r.onerror = () => reject(r.error);
		r.onblocked = () => resolve();
	});
}
"#)]
extern "C" {
    #[wasm_bindgen(js_name = now)]
    fn now_js() -> f64;
    #[wasm_bindgen(js_name = monotonic)]
    fn monotonic_js() -> f64;
    #[wasm_bindgen(js_name = sleep)]
    fn sleep_js(ms: f64) -> Promise;
    #[wasm_bindgen(js_name = background)]
    fn background_js() -> Promise;
    #[wasm_bindgen(js_name = http)]
    fn http_js(method: &str, url: &str, headers: JsValue, body: JsValue, timeout_ms: f64, abort_key: &str) -> Promise;
    #[wasm_bindgen(js_name = abort)]
    fn abort_js(key: &str);
    #[wasm_bindgen(js_name = upload)]
    fn upload_js(url: &str, headers: Array, body: Uint8Array, on_progress: &js_sys::Function, timeout_ms: f64, abort_key: &str) -> Promise;
    #[wasm_bindgen(js_name = idbDelete)]
    fn idb_delete_js(name: &str) -> Promise;
}

pub fn now_ms() -> u64 {
    now_js() as u64
}

pub fn monotonic() -> f64 {
    monotonic_js()
}

pub async fn background() {
    let _ = JsFuture::from(background_js()).await;
}

pub async fn sleep(ms: u64) {
    let _ = JsFuture::from(sleep_js(ms as f64)).await;
}

pub fn spawn<F: std::future::Future<Output = ()> + 'static>(f: F) {
    wasm_bindgen_futures::spawn_local(f);
}

pub fn info(m: &str) {
    web_sys::console::info_1(&m.into());
}

pub fn warn(m: &str) {
    web_sys::console::warn_1(&m.into());
}

pub fn error(m: &str) {
    web_sys::console::error_1(&m.into());
}

/// A timestamp's day where the user is: (year, month from 1, day), and its local midnight.
pub fn local_day(ts: u64) -> (i32, u32, u32, u64) {
    let d = js_sys::Date::new(&JsValue::from_f64(ts as f64));
    let (y, m, day) = (d.get_full_year() as i32, d.get_month(), d.get_date());
    let midnight = js_sys::Date::new_with_year_month_day(y as u32, m as i32, day as i32).get_time() as u64;
    (y, m + 1, day, midnight)
}

fn headers_array(headers: &[(&str, String)]) -> Array {
    let a = Array::new();
    for (k, v) in headers {
        a.push(&JsValue::from_str(k));
        a.push(&JsValue::from_str(v));
    }
    a
}

fn headers_object(headers: &[(&str, String)]) -> JsValue {
    let o = js_sys::Object::new();
    for (k, v) in headers {
        let _ = js_sys::Reflect::set(&o, &JsValue::from_str(k), &JsValue::from_str(v));
    }
    o.into()
}

fn parse_response(v: JsValue) -> HttpResponse {
    let a: Array = v.unchecked_into();
    let status = a.get(0).as_f64().unwrap_or(0.0) as u16;
    let h: Array = a.get(1).unchecked_into();
    let mut headers = Vec::new();
    let mut i = 0;
    while i + 1 < h.length() {
        headers.push((h.get(i).as_string().unwrap_or_default(), h.get(i + 1).as_string().unwrap_or_default()));
        i += 2;
    }
    let body = Uint8Array::new(&a.get(2)).to_vec();
    HttpResponse { status, headers, body }
}

pub fn js_error(e: &JsValue) -> String {
    if let Some(s) = e.as_string() {
        return s;
    }
    if let Ok(m) = js_sys::Reflect::get(e, &JsValue::from_str("message"))
        && let Some(s) = m.as_string()
    {
        let name = js_sys::Reflect::get(e, &JsValue::from_str("name")).ok().and_then(|n| n.as_string()).unwrap_or_default();
        return if name == "TimeoutError" { "Timed out".to_owned() } else { s };
    }
    format!("{e:?}")
}

/// Sends one request. `Err` only when no answer came (offline, timed out, refused).
pub async fn http(method: &str, url: &str, headers: &[(&str, String)], body: Option<&[u8]>, timeout_ms: u64) -> Result<HttpResponse, String> {
    http_abortable(method, url, headers, body, timeout_ms, "").await
}

/// The same, abortable with `abort(key)`. The key `low` instead yields to what's on screen.
pub async fn http_abortable(method: &str, url: &str, headers: &[(&str, String)], body: Option<&[u8]>, timeout_ms: u64, key: &str) -> Result<HttpResponse, String> {
    let body = match body {
        Some(b) => Uint8Array::from(b).into(),
        None => JsValue::UNDEFINED,
    };
    let p = http_js(method, url, headers_object(headers), body, timeout_ms as f64, key);
    JsFuture::from(p).await.map(parse_response).map_err(|e| js_error(&e))
}

/// Aborts the request (or upload) sent with this key, if it's still going.
pub fn abort(key: &str) {
    abort_js(key);
}

/// Uploads `body`, reporting the bytes sent so far; abortable with `abort(key)`.
pub async fn upload(url: &str, headers: &[(&str, String)], body: &[u8], progress: Progress, timeout_ms: u64, key: &str) -> Result<HttpResponse, String> {
    let cb = Closure::<dyn Fn(f64, f64)>::new(move |loaded: f64, _total: f64| progress(loaded as u64));
    let p = upload_js(url, headers_array(headers), Uint8Array::from(body), cb.as_ref().unchecked_ref(), timeout_ms as f64, key);
    let res = JsFuture::from(p).await.map(parse_response).map_err(|e| js_error(&e));
    drop(cb);
    res
}

/// An account's database: SQLite (SQLCipher) on OPFS, through the pool of sync access handles.
/// The engine has the worker to itself, so a call runs at once, on its thread.
#[derive(Clone)]
pub struct Db(std::rc::Rc<DbConn>);

/// The connection, until it's closed or the last of its `Db`s goes, whichever is first.
pub struct DbConn(std::cell::RefCell<Option<rusqlite::Connection>>);

impl DbConn {
    fn shut(&self) {
        if let Some(c) = self.0.borrow_mut().take() {
            drop(c);
            OPEN.with(|n| n.set(n.get() - 1));
            let_go();
        }
    }
}

impl Drop for DbConn {
    fn drop(&mut self) {
        self.shut();
    }
}

/// Files in the pool: the database, its WAL, a journal and a temporary file, twice over (an
/// account's store being deleted while a new one opens).
const SLOTS: usize = 8;

thread_local! {
    static POOL: std::cell::RefCell<Option<std::rc::Rc<sqlite_wasm_vfs::sahpool::OpfsSAHPoolUtil>>> = const { std::cell::RefCell::new(None) };
    /// Databases open: the pool's files are held while there are any, and only then.
    static OPEN: std::cell::Cell<usize> = const { std::cell::Cell::new(0) };
}

/// The pool of OPFS files every database lives in, made SQLite's default VFS. Its handles are
/// exclusive, origin-wide, so the engine holds them only while it uses them (`let_go`), and only
/// while it holds the store (session.ts).
async fn pool() -> Result<std::rc::Rc<sqlite_wasm_vfs::sahpool::OpfsSAHPoolUtil>, String> {
    if let Some(p) = POOL.with(|p| p.borrow().clone()) {
        if p.is_paused() {
            p.resume().await.map_err(|e| format!("OPFS: {e}"))?;
        }
        return Ok(p);
    }
    let cfg = sqlite_wasm_vfs::sahpool::OpfsSAHPoolCfgBuilder::new().directory(".chat").initial_capacity(SLOTS).build();
    // The store's lock outlives a worker that's ended (a reload, a closed tab, a restarted
    // engine) by nothing; its handles, which the browser closes as it tears the worker down, can
    // outlive it by a moment.
    let mut tries = 0;
    let util = loop {
        match sqlite_wasm_vfs::sahpool::install::<sqlite_wasm_rs::WasmOsCallback>(&cfg, true).await {
            Ok(u) => break u,
            Err(e) if tries < 40 => {
                tries += 1;
                warn(&format!("[store] OPFS isn't free yet ({e}), trying again"));
                sleep(250).await;
            }
            Err(e) => return Err(format!("OPFS: {e}")),
        }
    };
    let util = std::rc::Rc::new(util);
    POOL.with(|p| *p.borrow_mut() = Some(util.clone()));
    Ok(util)
}

/// No database open: the pool's files go, for whichever engine opens the store next.
fn let_go() {
    if OPEN.with(|n| n.get()) > 0 {
        return;
    }
    if let Some(p) = POOL.with(|p| p.borrow().clone())
        && !p.is_paused()
        && let Err(e) = p.pause()
    {
        warn(&format!("[store] couldn't let go of OPFS: {e}"));
    }
}

/// Where an account's store is, by its prefix: a file in the pool.
pub fn db_name(prefix: &str) -> String {
    format!("/{prefix}.sqlite3")
}

/// Opens (or makes) a database, with its key. One process has it: locked for good, its WAL in
/// memory rather than shared memory (which OPFS has none of).
pub async fn db_open(name: &str, key: &[u8; 32]) -> Result<Db, String> {
    let c = async {
        let p = pool().await?;
        p.ensure_capacity(SLOTS).await.map_err(|e| e.to_string())?;
        // More than that (a pool an earlier build grew a slot set on every open): the unused go.
        if p.capacity() > SLOTS {
            let _ = p.reduce_capacity(p.capacity() - SLOTS).await;
        }
        let c = rusqlite::Connection::open(name).map_err(|e| e.to_string())?;
        super::db_key(&c, key).map_err(|e| e.to_string())?;
        c.execute_batch("PRAGMA locking_mode = EXCLUSIVE; PRAGMA journal_mode = WAL; PRAGMA synchronous = NORMAL; PRAGMA journal_size_limit = 4194304; PRAGMA temp_store = MEMORY; PRAGMA cache_size = -12288; PRAGMA wal_autocheckpoint = 256;")
            .map_err(|e| e.to_string())?;
        super::wal::install(&c).map_err(|e| e.to_string())?;
        Ok::<_, String>(c)
    }
    .await;
    match c {
        Ok(c) => {
            OPEN.with(|n| n.set(n.get() + 1));
            Ok(Db(std::rc::Rc::new(DbConn(std::cell::RefCell::new(Some(c))))))
        }
        Err(e) => {
            let_go();
            Err(e)
        }
    }
}

/// Runs `f` with the connection.
pub async fn db_call<T: 'static>(db: &Db, f: impl FnOnce(&mut rusqlite::Connection) -> rusqlite::Result<T> + 'static) -> Result<T, String> {
    let mut g = db.0.0.borrow_mut();
    let c = g.as_mut().ok_or_else(|| "The store is closed".to_owned())?;
    f(c).map_err(|e| e.to_string())
}

/// Lets go of the database (its file stays).
pub fn db_close(db: &Db) {
    db.0.shut();
}

/// The account's crypto store, with its key.
pub async fn crypto_store(prefix: &str, store_key: &[u8; 32]) -> Result<std::sync::Arc<matrix_sdk_crypto::store::DynCryptoStore>, String> {
    let s = matrix_sdk_indexeddb::IndexeddbCryptoStore::open_with_key(prefix, store_key).await.map_err(|e| e.to_string())?;
    Ok(matrix_sdk_crypto::store::IntoCryptoStore::into_crypto_store(s))
}

/// In the browser one worker holds the store (a Web Lock): no other process to take turns with.
pub struct FileLock;

#[allow(dead_code)]
pub async fn lock_file(_path: &str) -> Result<FileLock, String> {
    Ok(FileLock)
}

/// Deletes an account's stores: its own and the crypto store.
pub async fn delete_account(prefix: &str) -> Result<(), String> {
    use rsqlite_vfs::VfsFilesManager as _;
    let p = pool().await?;
    for suffix in ["", "-wal", "-journal"] {
        let _ = p.remove(&format!("{}{suffix}", db_name(prefix)));
    }
    let_go();
    let _ = db_delete(&format!("{prefix}::matrix-sdk-crypto")).await;
    let _ = db_delete(&format!("{prefix}::matrix-sdk-crypto-meta")).await;
    Ok(())
}

async fn db_delete(name: &str) -> Result<(), String> {
    JsFuture::from(idb_delete_js(name)).await.map(|_| ()).map_err(|e| js_error(&e))
}
