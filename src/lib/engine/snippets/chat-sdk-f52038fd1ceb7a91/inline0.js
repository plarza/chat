// @ts-nocheck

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
