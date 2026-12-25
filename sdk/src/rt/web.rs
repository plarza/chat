//! The browser, as the engine sees it: fetch, IndexedDB, timers, the clock and the console.
//!
//! Each is a few lines of JavaScript that answer with a promise, so Rust awaits plain values and
//! never holds a JS callback across an await. Everything here works in a SharedWorker and in a
//! dedicated one alike.

use js_sys::{Array, Promise, Uint8Array};
use wasm_bindgen::prelude::*;
use wasm_bindgen_futures::JsFuture;

use super::{HttpResponse, Progress};
use crate::error::Error;
use aza_store::rusqlite;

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

// An answer whose body comes piece by piece: its status, and what reads the next piece.
export async function stream(url, headers, body) {
	const res = await fetch(url, { method: 'POST', headers, body, priority: 'low', cache: 'no-store' });
	const reader = res.body.getReader();
	return [res.status, async () => (await reader.read()).value];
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
// Folders of the browser's private files.
async function folder(path) {
	const parts = path.split('/');
	const name = parts.pop();
	let at = await navigator.storage.getDirectory();
	for (const p of parts) at = await at.getDirectoryHandle(p);
	return [at, name];
}
export async function folderExists(path) {
	try {
		const [at, name] = await folder(path);
		await at.getDirectoryHandle(name);
		return true;
	} catch (e) {
		if (e.name === 'NotFoundError') return false;
		throw e;
	}
}
export async function folderDelete(path) {
	for (let tries = 0; ; tries++) {
		try {
			const [at, name] = await folder(path);
			return await at.removeEntry(name, { recursive: true });
		} catch (e) {
			if (e.name === 'NotFoundError') return;
			// A file can stay held for a moment after it's let go.
			if (tries === 8) throw e;
			await sleep(128);
		}
	}
}
"#)]
extern "C" {
    #[wasm_bindgen(js_name = folderExists)]
    fn folder_exists_js(path: &str) -> Promise;
    #[wasm_bindgen(js_name = folderDelete)]
    fn folder_delete_js(path: &str) -> Promise;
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
    #[wasm_bindgen(js_name = stream)]
    fn stream_js(url: &str, headers: JsValue, body: Uint8Array) -> Promise;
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

/// An answer whose body comes piece by piece.
pub struct Streamed {
    pub status: u16,
    next: js_sys::Function,
}

impl Streamed {
    /// The next of it, or nothing at its end.
    pub async fn next(&mut self) -> Result<Option<Vec<u8>>, String> {
        let p: Promise = self.next.call0(&JsValue::NULL).map_err(|e| js_error(&e))?.unchecked_into();
        let v = JsFuture::from(p).await.map_err(|e| js_error(&e))?;
        Ok((!v.is_undefined()).then(|| Uint8Array::new(&v).to_vec()))
    }
}

/// Sends a request and answers as soon as its headers are here.
pub async fn stream(url: &str, headers: &[(&str, String)], body: &[u8]) -> Result<Streamed, String> {
    let a: Array = JsFuture::from(stream_js(url, headers_object(headers), Uint8Array::from(body))).await.map_err(|e| js_error(&e))?.unchecked_into();
    Ok(Streamed { status: a.get(0).as_f64().unwrap_or(0.0) as u16, next: a.get(1).unchecked_into() })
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

/// An account's stores, by name: aza-store keeps each in a folder of its own in OPFS.
pub fn store_paths(prefix: &str) -> Result<(String, String), Error> {
    Ok((prefix.to_owned(), format!("{prefix}-media")))
}

/// Where the app before this one kept every account's store: a pool of files in OPFS.
const OLD_FOLDER: &str = ".chat";
const OLD_VFS: &str = "chat-old";
type Pool = sqlite_wasm_vfs::sahpool::OpfsSAHPoolUtil;

thread_local! {
    static OLD: std::cell::RefCell<Option<std::rc::Rc<Pool>>> = const { std::cell::RefCell::new(None) };
}

async fn old_pool() -> Result<Option<std::rc::Rc<Pool>>, Error> {
    if let Some(p) = OLD.with_borrow(Clone::clone) {
        if p.is_paused() {
            p.resume().await.map_err(|e| Error::Store(format!("OPFS: {e}")))?;
        }
        return Ok(Some(p));
    }
    // Not being able to tell is an error: taken for "no", the account would look signed out.
    if !JsFuture::from(folder_exists_js(OLD_FOLDER)).await.map_err(|e| Error::Store(js_error(&e)))?.is_truthy() {
        return Ok(None);
    }
    let cfg = sqlite_wasm_vfs::sahpool::OpfsSAHPoolCfgBuilder::new().vfs_name(OLD_VFS).directory(OLD_FOLDER).initial_capacity(4).build();
    // A worker of the old app that just ended can keep its files for a moment after its lock.
    let mut tries = 0;
    let pool = loop {
        match sqlite_wasm_vfs::sahpool::install::<sqlite_wasm_rs::WasmOsCallback>(&cfg, false).await {
            Ok(p) => break std::rc::Rc::new(p),
            Err(_) if tries < 40 => {
                tries += 1;
                sleep(250).await;
            }
            Err(e) => return Err(Error::Store(format!("OPFS: {e}"))),
        }
    };
    OLD.with_borrow_mut(|p| *p = Some(pool.clone()));
    Ok(Some(pool))
}

/// The store of the app before this one, if there is one (`store::old`).
pub async fn old_store(prefix: &str, key: &[u8; 32]) -> Result<Option<rusqlite::Connection>, Error> {
    use rsqlite_vfs::VfsFilesManager as _;
    let Some(pool) = old_pool().await? else { return Ok(None) };
    let name = format!("/{prefix}.sqlite3");
    if !pool.contains(&name).map_err(|e| Error::Store(format!("OPFS: {e}")))? {
        let _ = pool.pause();
        return Ok(None);
    }
    let open = || {
        let flags = rusqlite::OpenFlags::SQLITE_OPEN_READ_WRITE | rusqlite::OpenFlags::SQLITE_OPEN_NO_MUTEX;
        let c = rusqlite::Connection::open_with_flags_and_vfs(&name, flags, OLD_VFS)?;
        c.execute_batch("PRAGMA locking_mode = EXCLUSIVE")?;
        super::old_opened(c, key)
    };
    open().map_err(|e| aza_store::Error::from(e).into())
}

pub async fn delete_old_store(_prefix: &str) -> Result<(), Error> {
    if let Some(pool) = OLD.with_borrow_mut(Option::take) {
        let _ = pool.pause();
    }
    JsFuture::from(folder_delete_js(OLD_FOLDER)).await.map(drop).map_err(|e| Error::Store(js_error(&e)))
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

pub fn try_lock_file(_path: &str) -> Option<FileLock> {
    Some(FileLock)
}

/// Deletes an account's stores: its own and the crypto store.
pub async fn delete_account(prefix: &str) -> Result<(), String> {
    let _ = delete_old_store(prefix).await;
    for name in [prefix.to_owned(), format!("{prefix}-media")] {
        let _ = JsFuture::from(folder_delete_js(&format!(".store/{name}"))).await;
    }
    let _ = db_delete(&format!("{prefix}::matrix-sdk-crypto")).await;
    let _ = db_delete(&format!("{prefix}::matrix-sdk-crypto-meta")).await;
    Ok(())
}

async fn db_delete(name: &str) -> Result<(), String> {
    JsFuture::from(idb_delete_js(name)).await.map(|_| ()).map_err(|e| js_error(&e))
}
