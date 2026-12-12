// What this device remembers between visits, so the app paints at once: the room list, the
// spaces, and the last messages of the rooms you looked at. A visit starts from it while the
// worker loads the SDK and restores the session, and the live state replaces it as it arrives.
//
// It holds message text, so it's encrypted at rest like the SDK's own store: AES-GCM under a
// key that can't leave the browser (kept in IndexedDB as a non-extractable CryptoKey). It's
// written when the browser is idle, and cleared on signing out.

import type { RoomSummary, Space, TItem } from '#lib/protocol.ts';

export interface Remembered {
	userId: string;
	homeserver?: string;
	displayName?: string;
	avatarUrl?: string;
	order: string[];
	rooms: RoomSummary[];
	spaces: Space[];
	spaceOrder: string[];
}

const DB = 'chat-cache';
const STORE = 'kv';
/** Rooms whose last messages are kept, most recently viewed first. */
const ROOMS_KEPT = 12;
/** Items kept per room: enough to fill a tall screen. */
const ITEMS_KEPT = 60;
/** One screen while the worker sends its snapshot. The disk cache can fill
 * a larger screen on cold start, when loading the engine takes longer. */
const PREVIEW_ITEMS = 24;
const PREVIEW_ROOMS = Math.floor(ROOMS_KEPT * ITEMS_KEPT / PREVIEW_ITEMS);

let dbp: Promise<IDBDatabase> | undefined;
function db(): Promise<IDBDatabase> {
	dbp ??= new Promise((resolve, reject) => {
		const req = indexedDB.open(DB, 1);
		req.onupgradeneeded = () => req.result.createObjectStore(STORE);
		req.onsuccess = () => resolve(req.result);
		req.onerror = () => reject(req.error);
	});
	return dbp;
}

async function op<T>(mode: IDBTransactionMode, fn: (s: IDBObjectStore) => IDBRequest<T>): Promise<T> {
	const d = await db();
	return new Promise((resolve, reject) => {
		const req = fn(d.transaction(STORE, mode).objectStore(STORE));
		req.onsuccess = () => resolve(req.result);
		req.onerror = () => reject(req.error);
	});
}

let keyp: Promise<CryptoKey> | undefined;
function key(): Promise<CryptoKey> {
	keyp ??= (async () => {
		const k = await op<CryptoKey | undefined>('readonly', (s) => s.get('key'));
		if (k) return k;
		const made = await crypto.subtle.generateKey({ name: 'AES-GCM', length: 256 }, false, ['encrypt', 'decrypt']);
		// Two tabs can see an empty database. Only one key may win.
		try {
			await op('readwrite', (s) => s.add(made, 'key'));
			return made;
		} catch (e) {
			if (!(e instanceof DOMException && e.name === 'ConstraintError')) throw e;
			const winner = await op<CryptoKey | undefined>('readonly', (s) => s.get('key'));
			if (!winner) throw e;
			return winner;
		}
	})();
	return keyp;
}

async function seal(value: unknown) {
	const iv = crypto.getRandomValues(new Uint8Array(12));
	const data = await crypto.subtle.encrypt({ name: 'AES-GCM', iv }, await key(), new TextEncoder().encode(JSON.stringify(value)));
	return { iv, data };
}

async function open<T>(sealed: { iv: Uint8Array; data: ArrayBuffer } | undefined): Promise<T | undefined> {
	if (!sealed) return undefined;
	const plain = await crypto.subtle.decrypt({ name: 'AES-GCM', iv: sealed.iv as Uint8Array<ArrayBuffer> }, await key(), sealed.data);
	return JSON.parse(new TextDecoder().decode(plain)) as T;
}

/** The remembered state, if there is any (and it can be read). */
export async function remembered(): Promise<Remembered | undefined> {
	try {
		return await open<Remembered>(await op('readonly', (s) => s.get('state')));
	} catch {
		return undefined;
	}
}

/** A room's remembered last messages. */
export async function rememberedTimeline(roomId: string): Promise<TItem[] | undefined> {
	const pending = recentItems.get(roomId);
	if (pending) return pending;
	try {
		return await open<TItem[]>(await op('readonly', (s) => s.get(`tl:${roomId}`)));
	} catch {
		return undefined;
	}
}

// Writes wait for a quiet moment and coalesce: the room list can change many times a second.
const idle = (fn: () => void) => ('requestIdleCallback' in globalThis ? requestIdleCallback(fn, { timeout: 4000 }) : setTimeout(fn, 200));
const dirty = new Map<string, () => unknown>();
let scheduled: ReturnType<typeof setTimeout> | undefined;
let cleared = false;
let generation = 0;
let writes = Promise.resolve();

function schedule(name: string, value: () => unknown) {
	if (cleared) return;
	dirty.set(name, value);
	scheduled ??= setTimeout(() => idle(flush), 1500);
}

// Leaving or hiding the page doesn't wait for a quiet moment: the next visit paints from this.
if (typeof addEventListener === 'function') {
	const now = () => {
		if (!dirty.size) return;
		clearTimeout(scheduled);
		void flush();
	};
	addEventListener('pagehide', now);
	addEventListener('visibilitychange', () => document.visibilityState === 'hidden' && now());
}

function flush() {
	scheduled = undefined;
	const jobs = [...dirty];
	dirty.clear();
	const current = generation;
	writes = writes.then(() => persist(jobs, current));
	return writes;
}

async function persist(jobs: [string, () => unknown][], current: number) {
	for (const [name, value] of jobs) {
		if (generation !== current) return;
		try {
			const sealed = await seal(value());
			if (generation === current) await op('readwrite', (s) => s.put(sealed, name));
		} catch (e) {
			console.warn('[cache] write failed', e);
		}
	}
	// Keep the most recently viewed rooms' messages; forget the rest.
	const viewed = jobs.filter(([name]) => name.startsWith('tl:')).map(([name]) => name.slice(3));
	if (!viewed.length || generation !== current) return;
	try {
		const recent = (await op<string[] | undefined>('readonly', (s) => s.get('recent'))) ?? [];
		if (generation !== current) return;
		const next = [...viewed.reverse(), ...recent.filter((id) => !viewed.includes(id))];
		const dropped = next.splice(ROOMS_KEPT);
		await op('readwrite', (s) => s.put(next, 'recent'));
		for (const id of dropped) await op('readwrite', (s) => s.delete(`tl:${id}`));
	} catch {}
}

export function rememberState(state: () => Remembered) {
	cleared = false;
	schedule('state', state);
}

// Retain a bounded tail, never the whole scrolled history. Paging backwards
// usually leaves the tail identical and needs no new encryption or disk I/O.
const recentItems = new Map<string, TItem[]>();
export function rememberTimeline(roomId: string, items: TItem[], previous: TItem[]) {
	if (cleared) return;
	const old = recentItems.get(roomId);
	const start = Math.max(0, items.length - ITEMS_KEPT);
	const prior = Math.max(0, previous.length - ITEMS_KEPT);
	if (old && items.length - start === previous.length - prior) {
		let same = true;
		for (let i = start; i < items.length; i++) {
			if (items[i] !== previous[prior + i - start]) { same = false; break; }
		}
		if (same) return;
	}
	recentItems.delete(roomId);
	recentItems.set(roomId, items.slice(-PREVIEW_ITEMS));
	if (recentItems.size > PREVIEW_ROOMS) recentItems.delete(recentItems.keys().next().value!);
	const tail = items.slice(start);
	schedule(`tl:${roomId}`, () => tail);
}

/** In-memory data that belongs to this account, such as link previews. */
export const onForget = new Set<() => void>();

/** Forget everything: signed out, or someone else signed in. */
export async function forget() {
	cleared = true;
	recentItems.clear();
	for (const clear of onForget) clear();
	generation++;
	clearTimeout(scheduled);
	scheduled = undefined;
	dirty.clear();
	keyp = undefined;
	try {
		await op('readwrite', (s) => s.clear());
	} catch {}
	// And the avatars kept beside it (media.ts).
	try {
		for (const k of await caches.keys()) if (k.startsWith('chat-avatars-')) await caches.delete(k);
	} catch {}
}
