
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
