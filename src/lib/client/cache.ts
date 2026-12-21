// Startup and room previews are disposable. The worker owns the durable
// account. Keep the v1 representation so an upgrade can still paint offline.
import type { RoomSummary, Space, TItem } from '#lib/protocol.ts';

export interface Remembered {
	userId: string;
	deviceId?: string;
	homeserver?: string;
	displayName?: string;
	avatarUrl?: string;
	order: string[];
	rooms: RoomSummary[];
	spaces: Space[];
	spaceOrder: string[];
}

const STORE = 'kv';
const DISK_ROOMS = 12;
const DISK_ROWS = 60;
const MEMORY_ROWS = 24;
const MEMORY_ROOMS = Math.floor(DISK_ROOMS * DISK_ROWS / MEMORY_ROWS);

type Key = { key: CryptoKey; stamp: string };
type Box = { iv: Uint8Array<ArrayBuffer>; data: ArrayBuffer };
type Job = () => unknown;
let opening: Promise<IDBDatabase> | undefined;
let generation = 0;
let suspended = false;
let writer: Key | undefined;
let clearing = Promise.resolve();
let queue = Promise.resolve();

function database(): Promise<IDBDatabase> {
	return opening ??= new Promise((resolve, reject) => {
		const request = indexedDB.open('chat-cache', 1);
		request.onupgradeneeded = () => request.result.createObjectStore(STORE);
		request.onsuccess = () => {
			const db = request.result;
			db.onversionchange = () => { db.close(); opening = undefined; };
			db.onclose = () => { opening = undefined; };
			resolve(db);
		};
		request.onerror = () => { opening = undefined; reject(request.error); };
	});
}

// IDBRequest.success alone doesn't guarantee that the transaction committed.
// Issue dependent requests from a request handler while the transaction is active.
async function transaction<T>(mode: IDBTransactionMode, start: (store: IDBObjectStore, done: (value: T) => void) => void) {
	const db = await database();
	return new Promise<T>((resolve, reject) => {
		const tx = db.transaction(STORE, mode);
		let value: T;
		tx.oncomplete = () => resolve(value);
		tx.onabort = () => reject(tx.error ?? new Error('Cache transaction aborted'));
		try { start(tx.objectStore(STORE), (result) => { value = result; }); }
		catch (error) { tx.abort(); reject(error); }
	});
}

// One non-extractable key per cache lifetime. Binding a stamp to the key
// allows an already-running writer in another tab to notice sign-out inside
// the very transaction that would otherwise recreate an old conversation.
async function bind(current: number) {
	if (writer) return writer;
	const made = await crypto.subtle.generateKey({ name: 'AES-GCM', length: 256 }, false, ['encrypt', 'decrypt']);
	if (generation !== current) return;
	const found = await transaction<Key | undefined>('readwrite', (s, done) => {
		const existing = s.get('key');
		const id = s.get('stamp');
		id.onsuccess = () => {
			if (generation !== current) return done(undefined);
			const key = existing.result ?? made;
			const stamp = id.result ?? crypto.randomUUID();
			if (!existing.result) s.add(key, 'key');
			if (!id.result) s.add(stamp, 'stamp');
			done({ key, stamp });
		};
	});
	if (generation !== current) return;
	writer = found;
	return found;
}

const encoder = new TextEncoder();
const decoder = new TextDecoder();

async function seal(key: CryptoKey, value: unknown): Promise<Box> {
	const iv = crypto.getRandomValues(new Uint8Array(12));
	const data = await crypto.subtle.encrypt({ name: 'AES-GCM', iv }, key, encoder.encode(JSON.stringify(value)));
	return { iv, data };
}

// On a return visit, read the directory and selected room with the same
// key and snapshot. Waiting for the shell to mount before reading the
// timeline adds a second storage round trip and a blank conversation frame.
async function fetchBoxes(names: string[]) {
	if (suspended) return;
	const current = generation;
	try {
		await clearing;
		const entry = await transaction<{ key?: CryptoKey; stamp?: string; boxes: (Box | undefined)[] }>('readonly', (s, done) => {
			const key = s.get('key');
			const id = s.get('stamp');
			const boxes = names.map((name) => s.get(name));
			boxes[boxes.length - 1].onsuccess = () => done({
				key: key.result, stamp: id.result, boxes: boxes.map((r) => r.result)
			});
		});
		const key = entry.key;
		if (current !== generation || !key || !entry.boxes[0]) return;
		if (writer && writer.stamp !== entry.stamp) return;
		if (entry.stamp) writer ??= { key, stamp: entry.stamp };
		const values = await Promise.all(entry.boxes.map(async (box): Promise<unknown> => {
			if (!box) return;
			try {
				const bytes = await crypto.subtle.decrypt({ name: 'AES-GCM', iv: box.iv }, key, box.data);
				return JSON.parse(decoder.decode(bytes));
			} catch {
				// A corrupt tail must not suppress the independent directory.
				return;
			}
		}));
		return current === generation ? values : undefined;
	} catch {
		// Storage unavailable. The engine can still supply both views.
		return;
	}
}

export async function remembered(roomId?: string) {
	const current = generation;
	const values = await fetchBoxes(roomId ? ['state', 'tl:' + roomId] : ['state']);
	if (!values || current !== generation) return;
	const state = values[0] as Remembered | undefined;
	const tail = values[1];
	if (roomId && state?.order.includes(roomId) && Array.isArray(tail)) stagePreview(roomId, tail);
	return state;
}

const memory = new Map<string, TItem[]>();
// Speculation uses only spare slots. It never evicts a room the user actually
// opened and never persists a preview to disk.
const staged = new Map<string, TItem[]>();
export const previewOf = (id: string) => memory.get(id) ?? staged.get(id);
export const canStage = () => !suspended && memory.size < MEMORY_ROOMS;
export function stagePreview(id: string, items: TItem[]) {
	if (!items.length || !canStage() || memory.has(id)) return;
	staged.set(id, items.slice(-MEMORY_ROWS));
	trimPreviews();
}
export function discardPreview(id: string) { staged.delete(id); }
function trimPreviews() {
	while (staged.size + memory.size > MEMORY_ROOMS) {
		const victim = staged.size ? staged : memory;
		victim.delete(victim.keys().next().value!);
	}
}
export async function rememberedTimeline(id: string) {
	return memory.get(id) ?? (await fetchBoxes(['tl:' + id]))?.[0] as TItem[] | undefined;
}

const dirty = new Map<string, Job>();
let timer: ReturnType<typeof setTimeout> | undefined;
let idle: number | undefined;

function schedule(name: string, value: Job) {
	dirty.delete(name);
	dirty.set(name, value);
	if (timer !== undefined || idle !== undefined) return;
	timer = setTimeout(() => {
		timer = undefined;
		if (typeof requestIdleCallback !== 'function') void flush();
		else idle = requestIdleCallback(() => { idle = undefined; void flush(); }, { timeout: 4000 });
	}, 1500);
}

function cancelTimer() {
	clearTimeout(timer);
	timer = undefined;
	if (idle !== undefined) cancelIdleCallback(idle);
	idle = undefined;
}

async function persist(current: number, batch: Map<string, Job>) {
	await clearing;
	if (generation !== current) return;
	const key = await bind(current);
	if (!key || generation !== current) return;

	// Only encrypt the entries that will survive this commit. Encryption runs
	// outside IndexedDB so other tabs can read while Web Crypto is working.
	const latest = [...batch.keys()].filter((name) => name.startsWith('tl:')).reverse().slice(0, DISK_ROOMS);
	const names = batch.has('state') ? ['state', ...latest] : latest;
	const boxes = await Promise.all(names.map((name) => seal(key.key, batch.get(name)!())));
	if (generation !== current) return;
	await transaction<void>('readwrite', (s) => {
		const recent = latest.length ? s.get('recent') : undefined;
		const stamp = s.get('stamp');
		stamp.onsuccess = () => {
			if (generation !== current || stamp.result !== key.stamp) return;
			for (let i = 0; i < names.length; i++) s.put(boxes[i], names[i]);
			if (!recent) return;
			const ids = new Set(latest.map((name) => name.slice(3)));
			for (const id of recent.result ?? []) ids.add(id);
			const keep = [...ids];
			for (const id of keep.splice(DISK_ROOMS)) s.delete('tl:' + id);
			s.put(keep, 'recent');
		};
	});
}

/** Finish scheduled writes on page hide. A single commit publishes both
 * the encrypted tails and their replacement order, even with multiple tabs. */
export function flush() {
	cancelTimer();
	if (!dirty.size) return queue;
	const batch = new Map(dirty);
	dirty.clear();
	const current = generation;
	return queue = queue.then(() => persist(current, batch)).catch((e) => console.warn('[cache] write failed', e));
}

if (typeof addEventListener === 'function') {
	addEventListener('pagehide', flush);
	addEventListener('visibilitychange', () => { if (document.visibilityState === 'hidden') void flush(); });
}

export function rememberState(state: () => Remembered) {
	suspended = false;
	schedule('state', state);
}

export function rememberTimeline(id: string, items: TItem[], previous: TItem[]) {
	if (suspended) return;
	const count = Math.min(DISK_ROWS, items.length);
	if (memory.has(id) && count === Math.min(DISK_ROWS, previous.length)) {
		let same = true;
		for (let offset = 1; offset <= count; offset++) {
			if (items.at(-offset) !== previous.at(-offset)) { same = false; break; }
		}
		if (same) return;
	}
	staged.delete(id);
	memory.delete(id);
	memory.set(id, items.slice(-MEMORY_ROWS));
	trimPreviews();
	const tail = items.slice(-DISK_ROWS);
	schedule('tl:' + id, () => tail);
}

// One draft per tab and conversation. Reuse the account cache key so a
// reload can recover the text without exposing it in Web Storage. Keep the
// key and ciphertext separate, and clear a submitted draft synchronously.
const draftPrefix = 'chat.draft.';
export interface Draft {
	body: string;
	mentions: [string, string][];
	emotes: [string, string][];
}

function encode(bytes: Uint8Array) {
	let binary = '';
	for (let i = 0; i < bytes.length; i += 8192) binary += String.fromCharCode(...bytes.subarray(i, i + 8192));
	return btoa(binary);
}

export function tabDraft(id: string, restore: (draft: Draft) => void) {
	const name = draftPrefix + id;
	const current = generation;
	let revision = 0;
	let timer: ReturnType<typeof setTimeout> | undefined;
	const live = (token: number) => current === generation && revision === token && !suspended;

	async function read() {
		const saved = sessionStorage.getItem(name);
		if (!saved || !live(0)) return;
		await clearing;
		const entry = await bind(current);
		if (!entry || !live(0)) return;
		const [iv, data] = saved.split('.').map((s) => Uint8Array.from(atob(s), (c) => c.charCodeAt(0)));
		const bytes = await crypto.subtle.decrypt({ name: 'AES-GCM', iv }, entry.key, data);
		const value = JSON.parse(decoder.decode(bytes));
		if (live(0) && value.id === id) restore(value.draft);
	}

	async function write(token: number, draft: Draft) {
		await clearing;
		if (!live(token)) return;
		const entry = await bind(current);
		if (!entry || !live(token)) return;
		const { iv, data } = await seal(entry.key, { id, draft });
		if (live(token)) sessionStorage.setItem(name, encode(iv) + '.' + encode(new Uint8Array(data)));
	}

	// Storage can be disabled or full. The in-memory composer still works.
	void read().catch(() => {});
	return (get: (() => Draft) | undefined) => {
		const token = ++revision;
		clearTimeout(timer);
		if (!get) {
			try { sessionStorage.removeItem(name); } catch {}
		} else {
			timer = setTimeout(() => { void write(token, get()).catch(() => {}); }, 128);
		}
	};
}

export const onForget = new Set<() => void>();

export async function forget() {
	suspended = true;
	generation++;
	cancelTimer();
	dirty.clear();
	memory.clear();
	staged.clear();
	writer = undefined;
	for (const clear of onForget) clear();
	try {
		for (const name of Object.keys(sessionStorage)) if (name.startsWith(draftPrefix)) sessionStorage.removeItem(name);
	} catch {}
	clearing = clearing.then(() => transaction<void>('readwrite', (s) => { s.clear(); })).catch(() => {});
	await clearing;
	try {
		for (const k of await caches.keys()) if (k.startsWith('chat-avatars-')) await caches.delete(k);
	} catch {}
}
