//! The browser, as the engine sees it: fetch, IndexedDB, timers and the clock.
//!
//! Each is a few lines of JavaScript that answer with a promise, so Rust awaits plain values and
//! never holds a JS callback across an await. Everything here works in a SharedWorker and in a
//! dedicated one alike.

use js_sys::{Array, Promise, Uint8Array};
use wasm_bindgen::prelude::*;
use wasm_bindgen_futures::JsFuture;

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

// An upload, with progress (fetch can't report it).
export function upload(url, headers, body, onProgress, timeoutMs) {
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
		uploads.set(onProgress, x);
	}).finally(() => uploads.delete(onProgress));
}
const uploads = new Map();
export function cancelUpload(onProgress) { uploads.get(onProgress)?.abort(); }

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
    pub fn now() -> f64;
    pub fn monotonic() -> f64;
    #[wasm_bindgen(js_name = sleep)]
    fn sleep_js(ms: f64) -> Promise;
    #[wasm_bindgen(js_name = http)]
    fn http_js(method: &str, url: &str, headers: JsValue, body: JsValue, timeout_ms: f64, abort_key: &str) -> Promise;
    /// Aborts the request sent with this key, if it's still going.
    pub fn abort(key: &str);
    #[wasm_bindgen(js_name = upload)]
    fn upload_js(url: &str, headers: Array, body: Uint8Array, on_progress: &js_sys::Function, timeout_ms: f64) -> Promise;
    #[wasm_bindgen(js_name = cancelUpload)]
    pub fn cancel_upload(on_progress: &js_sys::Function);
    #[wasm_bindgen(js_name = idbOpen)]
    fn idb_open_js(name: &str, stores: Array) -> Promise;
    #[wasm_bindgen(js_name = idbClose)]
    pub fn idb_close(db: &JsValue);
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
    now() as u64
}

pub async fn sleep(ms: u64) {
    let _ = JsFuture::from(sleep_js(ms as f64)).await;
}

/// An HTTP answer: the status, the few headers the engine reads, and the body.
#[derive(Debug)]
pub struct HttpResponse {
    pub status: u16,
    pub headers: Vec<(String, String)>,
    pub body: Vec<u8>,
}

impl HttpResponse {
    pub fn header(&self, name: &str) -> Option<&str> {
        self.headers.iter().find(|(n, _)| n == name).map(|(_, v)| v.as_str())
    }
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

/// The same, abortable with `abort(key)`.
pub async fn http_abortable(method: &str, url: &str, headers: &[(&str, String)], body: Option<&[u8]>, timeout_ms: u64, key: &str) -> Result<HttpResponse, String> {
    let body = match body {
        Some(b) => Uint8Array::from(b).into(),
        None => JsValue::UNDEFINED,
    };
    let p = http_js(method, url, headers_object(headers), body, timeout_ms as f64, key);
    JsFuture::from(p).await.map(parse_response).map_err(|e| js_error(&e))
}

/// Uploads `body` with progress reported to `on_progress(loaded, total)`.
pub async fn upload(url: &str, headers: &[(&str, String)], body: &[u8], on_progress: &js_sys::Function, timeout_ms: u64) -> Result<HttpResponse, String> {
    let p = upload_js(url, headers_array(headers), Uint8Array::from(body), on_progress, timeout_ms as f64);
    JsFuture::from(p).await.map(parse_response).map_err(|e| js_error(&e))
}

pub async fn idb_open(name: &str, stores: &[&str]) -> Result<JsValue, String> {
    let a: Array = stores.iter().map(|s| JsValue::from_str(s)).collect();
    JsFuture::from(idb_open_js(name, a)).await.map_err(|e| js_error(&e))
}

pub async fn idb_delete(name: &str) -> Result<(), String> {
    JsFuture::from(idb_delete_js(name)).await.map(|_| ()).map_err(|e| js_error(&e))
}

pub async fn idb_get(db: &JsValue, store: &str, key: &JsValue) -> Result<Option<Vec<u8>>, String> {
    let v = JsFuture::from(idb_get_js(db, store, key)).await.map_err(|e| js_error(&e))?;
    Ok(if v.is_undefined() || v.is_null() { None } else { Some(Uint8Array::new(&v).to_vec()) })
}

fn pairs(v: JsValue) -> Vec<(JsValue, Vec<u8>)> {
    let a: Array = v.unchecked_into();
    let mut out = Vec::with_capacity(a.length() as usize / 2);
    let mut i = 0;
    while i + 1 < a.length() {
        out.push((a.get(i), Uint8Array::new(&a.get(i + 1)).to_vec()));
        i += 2;
    }
    out
}

pub async fn idb_all(db: &JsValue, store: &str, range: Option<(&JsValue, &JsValue)>) -> Result<Vec<(JsValue, Vec<u8>)>, String> {
    let (lo, hi) = match range {
        Some((l, h)) => (l.clone(), h.clone()),
        None => (JsValue::UNDEFINED, JsValue::UNDEFINED),
    };
    let v = JsFuture::from(idb_all_js(db, store, &lo, &hi)).await.map_err(|e| js_error(&e))?;
    Ok(pairs(v))
}

pub async fn idb_last(db: &JsValue, store: &str, lower: &JsValue, upper: &JsValue, count: u32) -> Result<Vec<(JsValue, Vec<u8>)>, String> {
    let v = JsFuture::from(idb_last_js(db, store, lower, upper, count)).await.map_err(|e| js_error(&e))?;
    Ok(pairs(v))
}

/// A write to make atomically.
pub enum IdbOp {
    Put(&'static str, JsValue, Vec<u8>),
    Delete(&'static str, JsValue),
    DeleteRange(&'static str, JsValue, JsValue),
}

pub async fn idb_write(db: &JsValue, ops: Vec<IdbOp>, durable: bool) -> Result<(), String> {
    if ops.is_empty() {
        return Ok(());
    }
    let mut stores: Vec<&'static str> = Vec::new();
    let a = Array::new();
    for op in ops {
        let (store, entry) = match op {
            IdbOp::Put(s, k, v) => (s, Array::of3(&JsValue::from_str(s), &k, &Uint8Array::from(v.as_slice()))),
            IdbOp::Delete(s, k) => (s, Array::of2(&JsValue::from_str(s), &k)),
            IdbOp::DeleteRange(s, l, h) => (s, Array::of4(&JsValue::from_str(s), &l, &h, &JsValue::from_f64(0.0))),
        };
        if !stores.contains(&store) {
            stores.push(store);
        }
        a.push(&entry);
    }
    let s: Array = stores.iter().map(|s| JsValue::from_str(s)).collect();
    JsFuture::from(idb_write_js(db, a, s, durable)).await.map(|_| ()).map_err(|e| js_error(&e))
}

pub fn spawn<F: std::future::Future<Output = ()> + 'static>(f: F) {
    wasm_bindgen_futures::spawn_local(f);
}
