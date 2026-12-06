//! The browser, as the engine sees it: fetch, IndexedDB, timers, the clock and the console.
//!
//! Each is a few lines of JavaScript that answer with a promise, so Rust awaits plain values and
//! never holds a JS callback across an await. Everything here works in a SharedWorker and in a
//! dedicated one alike.

use js_sys::{Array, Promise, Uint8Array};
use wasm_bindgen::prelude::*;
use wasm_bindgen_futures::JsFuture;

use super::{HttpResponse, Key, Op, Progress};

#[wasm_bindgen(inline_js = r#"
export function now() { return Date.now(); }
export function monotonic() { return performance.now(); }
export function sleep(ms) { return new Promise((r) => setTimeout(r, ms)); }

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

// IndexedDB: one database per account, with the object stores the engine names.
export function idbOpen(name, stores) {
	return new Promise((resolve, reject) => {
		const r = indexedDB.open(name, 1);
		r.onupgradeneeded = () => { for (const s of stores) if (!r.result.objectStoreNames.contains(s)) r.result.createObjectStore(s); };
		r.onsuccess = () => {
			const db = r.result;
			// Another version wants the database (a sign-out deleting it): let go.
			db.onversionchange = () => db.close();
			resolve(db);
		};
		r.onerror = () => reject(r.error);
		r.onblocked = () => reject(new Error('The store is open elsewhere'));
	});
}
export function idbClose(db) { db.close(); }
export function idbDelete(name) {
	return new Promise((resolve, reject) => {
		const r = indexedDB.deleteDatabase(name);
		r.onsuccess = () => resolve();
		r.onerror = () => reject(r.error);
		r.onblocked = () => resolve();
	});
}
const done = (r) => new Promise((resolve, reject) => { r.onsuccess = () => resolve(r.result); r.onerror = () => reject(r.error); });
export function idbGet(db, store, key) {
	return done(db.transaction(store, 'readonly').objectStore(store).get(key));
}
// Every [key, value] in a store, or within [lower, upper].
export async function idbAll(db, store, lower, upper) {
	const s = db.transaction(store, 'readonly').objectStore(store);
	const range = lower === undefined ? undefined : IDBKeyRange.bound(lower, upper);
	const [keys, values] = await Promise.all([done(s.getAllKeys(range)), done(s.getAll(range))]);
	const out = new Array(keys.length * 2);
	for (let i = 0; i < keys.length; i++) { out[2 * i] = keys[i]; out[2 * i + 1] = values[i]; }
	return out;
}
// The last `count` [key, value]s at or below `upper` (and at or above `lower`), newest first.
export function idbLast(db, store, lower, upper, count) {
	return new Promise((resolve, reject) => {
		const out = [];
		const r = db.transaction(store, 'readonly').objectStore(store).openCursor(IDBKeyRange.bound(lower, upper), 'prev');
		r.onsuccess = () => {
			const c = r.result;
			if (!c || out.length >= 2 * count) return resolve(out);
			out.push(c.key, c.value);
			c.continue();
		};
		r.onerror = () => reject(r.error);
	});
}
// One atomic write: [store, key, value] puts, [store, key] deletes, [store, lower, upper, 0]
// range deletes, in order.
export function idbWrite(db, ops, stores, durable) {
	return new Promise((resolve, reject) => {
		const tx = db.transaction(stores, 'readwrite', { durability: durable ? 'strict' : 'relaxed' });
		for (const op of ops) {
			const s = tx.objectStore(op[0]);
			if (op.length === 3) s.put(op[2], op[1]);
			else if (op.length === 2) s.delete(op[1]);
			else s.delete(IDBKeyRange.bound(op[1], op[2]));
		}
		tx.oncomplete = () => resolve();
		tx.onerror = () => reject(tx.error);
		tx.onabort = () => reject(tx.error ?? new Error('Store write aborted'));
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
    #[wasm_bindgen(js_name = http)]
    fn http_js(method: &str, url: &str, headers: JsValue, body: JsValue, timeout_ms: f64, abort_key: &str) -> Promise;
    #[wasm_bindgen(js_name = abort)]
    fn abort_js(key: &str);
    #[wasm_bindgen(js_name = upload)]
    fn upload_js(url: &str, headers: Array, body: Uint8Array, on_progress: &js_sys::Function, timeout_ms: f64, abort_key: &str) -> Promise;
    #[wasm_bindgen(js_name = idbOpen)]
    fn idb_open_js(name: &str, stores: Array) -> Promise;
    #[wasm_bindgen(js_name = idbClose)]
    fn idb_close_js(db: &JsValue);
    #[wasm_bindgen(js_name = idbDelete)]
    fn idb_delete_js(name: &str) -> Promise;
    #[wasm_bindgen(js_name = idbGet)]
    fn idb_get_js(db: &JsValue, store: &str, key: &JsValue) -> Promise;
    #[wasm_bindgen(js_name = idbAll)]
    fn idb_all_js(db: &JsValue, store: &str, lower: &JsValue, upper: &JsValue) -> Promise;
    #[wasm_bindgen(js_name = idbLast)]
    fn idb_last_js(db: &JsValue, store: &str, lower: &JsValue, upper: &JsValue, count: u32) -> Promise;
    #[wasm_bindgen(js_name = idbWrite)]
    fn idb_write_js(db: &JsValue, ops: Array, stores: Array, durable: bool) -> Promise;
}

pub fn now_ms() -> u64 {
    now_js() as u64
}

pub fn monotonic() -> f64 {
    monotonic_js()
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

/// An account's database.
pub type Db = JsValue;

fn key(k: &Key) -> JsValue {
    match k {
        Key::Str(s) => JsValue::from_str(s),
        Key::Ev(room, seq) => Array::of2(&JsValue::from_str(room), &JsValue::from_f64(*seq as f64)).into(),
    }
}

/// Where an account's own store is, by its prefix.
pub fn db_name(prefix: &str) -> String {
    format!("{prefix}::chat")
}

pub async fn db_open(name: &str, stores: &[&str]) -> Result<Db, String> {
    let a: Array = stores.iter().map(|s| JsValue::from_str(s)).collect();
    JsFuture::from(idb_open_js(name, a)).await.map_err(|e| js_error(&e))
}

pub fn db_close(db: &Db) {
    idb_close_js(db);
}

pub async fn db_delete(name: &str) -> Result<(), String> {
    JsFuture::from(idb_delete_js(name)).await.map(|_| ()).map_err(|e| js_error(&e))
}

pub async fn db_get(db: &Db, store: &str, k: &Key) -> Result<Option<Vec<u8>>, String> {
    let v = JsFuture::from(idb_get_js(db, store, &key(k))).await.map_err(|e| js_error(&e))?;
    Ok(if v.is_undefined() || v.is_null() { None } else { Some(Uint8Array::new(&v).to_vec()) })
}

fn values(v: JsValue) -> Vec<Vec<u8>> {
    let a: Array = v.unchecked_into();
    let mut out = Vec::with_capacity(a.length() as usize / 2);
    let mut i = 1;
    while i < a.length() {
        out.push(Uint8Array::new(&a.get(i)).to_vec());
        i += 2;
    }
    out
}

/// Every value in a store, or within [lower, upper], in key order.
pub async fn db_all(db: &Db, store: &str, range: Option<(&Key, &Key)>) -> Result<Vec<Vec<u8>>, String> {
    let (lo, hi) = match range {
        Some((l, h)) => (key(l), key(h)),
        None => (JsValue::UNDEFINED, JsValue::UNDEFINED),
    };
    let v = JsFuture::from(idb_all_js(db, store, &lo, &hi)).await.map_err(|e| js_error(&e))?;
    Ok(values(v))
}

/// The last `count` values within [lower, upper], newest first.
pub async fn db_last(db: &Db, store: &str, lower: &Key, upper: &Key, count: u32) -> Result<Vec<Vec<u8>>, String> {
    let v = JsFuture::from(idb_last_js(db, store, &key(lower), &key(upper), count)).await.map_err(|e| js_error(&e))?;
    Ok(values(v))
}

/// Writes, atomically.
pub async fn db_write(db: &Db, ops: Vec<Op>, durable: bool) -> Result<(), String> {
    if ops.is_empty() {
        return Ok(());
    }
    let mut stores: Vec<&'static str> = Vec::new();
    let a = Array::new();
    for op in ops {
        let (store, entry) = match op {
            Op::Put(s, k, v) => (s, Array::of3(&JsValue::from_str(s), &key(&k), &Uint8Array::from(v.as_slice()))),
            Op::Delete(s, k) => (s, Array::of2(&JsValue::from_str(s), &key(&k))),
            Op::DeleteRange(s, l, h) => (s, Array::of4(&JsValue::from_str(s), &key(&l), &key(&h), &JsValue::from_f64(0.0))),
        };
        if !stores.contains(&store) {
            stores.push(store);
        }
        a.push(&entry);
    }
    let s: Array = stores.iter().map(|s| JsValue::from_str(s)).collect();
    JsFuture::from(idb_write_js(db, a, s, durable)).await.map(|_| ()).map_err(|e| js_error(&e))
}

/// The account's crypto store: with its key, or the passphrase of the previous engine's.
pub async fn crypto_store(prefix: &str, store_key: &[u8; 32], passphrase: Option<&str>) -> Result<std::sync::Arc<matrix_sdk_crypto::store::DynCryptoStore>, String> {
    let s = match passphrase {
        Some(p) => matrix_sdk_indexeddb::IndexeddbCryptoStore::open_with_passphrase(prefix, p).await,
        None => matrix_sdk_indexeddb::IndexeddbCryptoStore::open_with_key(prefix, store_key).await,
    }
    .map_err(|e| e.to_string())?;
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
    db_delete(&db_name(prefix)).await?;
    let _ = db_delete(&format!("{prefix}::matrix-sdk-crypto")).await;
    let _ = db_delete(&format!("{prefix}::matrix-sdk-crypto-meta")).await;
    Ok(())
}
