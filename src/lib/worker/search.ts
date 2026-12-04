// Message search across every chat, on this device: the server can't search encrypted chats, so
// the worker keeps its own index of the messages it has decrypted. Every chat's last three months
// are read in the background once, then whatever arrives is added as it does. It lives in
// IndexedDB beside the SDK's stores (and goes with them at sign-out), each message sealed with a
// key from the store's passphrase.

import type { MessageHit as Hit, RoomSummary, TEvent, TItem } from '#lib/protocol.ts';
import { handle } from './hub';
import { knownRooms, openRooms, watchSummaries } from './rooms';
import { ctx, currentStore, whenReady, whenStopped } from './session';
import { historyTimeline } from './timeline';
import type { TimelineDiff, TimelineItemInterface } from './sdk';
import { listOp, timelineItem } from './convert';
import { applyOps } from '#lib/protocol.ts';
import { emotesIn } from '#lib/client/snippet.ts';


interface Doc extends Hit {
	/** The words, lower case and without accents, for matching. */
	plain: string;
}

/** How far back the background reading goes in each chat. */
const BACK = 90 * 24 * 3600_000;
/** And at most this many messages a chat. */
const MAX = 4000;

let docs: Map<string, Doc> | undefined;
let loading: Promise<Map<string, Doc>> | undefined;
let db: Promise<IDBDatabase> | undefined;
let key: Promise<CryptoKey> | undefined;
/** Per chat: whether its three months have been read. */
let done = new Set<string>();
let generation = 0;

const fold = (s: string) => s.normalize('NFD').replace(/\p{M}/gu, '').toLowerCase();

function textOf(e: TEvent): string | undefined {
	const c = e.content;
	if (c.type === 'text') return c.body;
	if (c.type === 'media') return c.caption || undefined;
	if (c.type === 'poll') return c.question;
	return undefined;
}

function open(): Promise<IDBDatabase> {
	const store = currentStore();
	if (!store) return Promise.reject(new Error('Not signed in'));
	db ??= new Promise((resolve, reject) => {
		// Named after the SDK's store, so signing out deletes it with them.
		const req = indexedDB.open(`${store.storeName}-search`, 1);
		req.onupgradeneeded = () => {
			req.result.createObjectStore('docs', { keyPath: 'id' });
			req.result.createObjectStore('rooms', { keyPath: 'roomId' });
		};
		req.onsuccess = () => resolve(req.result);
		req.onerror = () => reject(req.error);
	});
	return db;
}

function sealKey(): Promise<CryptoKey> {
	const store = currentStore();
	if (!store) return Promise.reject(new Error('Not signed in'));
	key ??= (async () => {
		const raw = await crypto.subtle.importKey('raw', new TextEncoder().encode(store.passphrase), 'HKDF', false, ['deriveKey']);
		return crypto.subtle.deriveKey(
			{ name: 'HKDF', hash: 'SHA-256', salt: new TextEncoder().encode('chat message search'), info: new Uint8Array() },
			raw,
			{ name: 'AES-GCM', length: 256 },
			false,
			['encrypt', 'decrypt']
		);
	})();
	return key;
}

function all<T>(store: string): Promise<T[]> {
	return open().then(
		(d) =>
			new Promise((resolve, reject) => {
				const req = d.transaction(store).objectStore(store).getAll();
				req.onsuccess = () => resolve(req.result as T[]);
				req.onerror = () => reject(req.error);
			})
	);
}

function write(store: string, puts: unknown[], deletes: string[] = []): Promise<void> {
	if (!puts.length && !deletes.length) return Promise.resolve();
	return open().then(
		(d) =>
			new Promise((resolve, reject) => {
				const tx = d.transaction(store, 'readwrite');
				const s = tx.objectStore(store);
				for (const p of puts) s.put(p);
				for (const id of deletes) s.delete(id);
				tx.oncomplete = () => resolve();
				tx.onerror = () => reject(tx.error);
			})
	);
}

interface Sealed {
	id: string;
	iv: Uint8Array;
	data: ArrayBuffer;
}

function load(): Promise<Map<string, Doc>> {
	if (docs) return Promise.resolve(docs);
	const g = generation;
	loading ??= (async () => {
		const k = await sealKey();
		const [rows, rooms] = await Promise.all([all<Sealed>('docs'), all<{ roomId: string; done: boolean }>('rooms')]);
		const map = new Map<string, Doc>();
		const dec = new TextDecoder();
		await Promise.all(
			rows.map(async (r) => {
				try {
					const hit = JSON.parse(dec.decode(await crypto.subtle.decrypt({ name: 'AES-GCM', iv: r.iv as Uint8Array<ArrayBuffer> }, k, r.data))) as Hit;
					map.set(r.id, { ...hit, plain: fold(hit.text) });
				} catch {
					// Sealed with another session's key: it goes at the next write.
				}
			})
		);
		if (g !== generation) throw new Error('Signed out');
		done = new Set(rooms.filter((r) => r.done).map((r) => r.roomId));
		docs = map;
		return map;
	})();
	loading.catch(() => (loading = undefined));
	return loading;
}

/** Adds what a timeline shows to the index: new messages, edits, and removals. */
export async function indexItems(roomId: string, items: TItem[]) {
	const events = items.filter((i): i is TEvent => i.kind === 'event' && !!i.eventId);
	if (!events.length || !currentStore()) return;
	const map = await load().catch(() => undefined);
	if (!map) return;
	const k = await sealKey();
	const enc = new TextEncoder();
	const puts: Sealed[] = [];
	const deletes: string[] = [];
	for (const e of events) {
		const text = textOf(e)?.trim();
		const had = map.get(e.eventId!);
		if (!text) {
			if (had) {
				map.delete(e.eventId!);
				deletes.push(e.eventId!);
			}
			continue;
		}
		if (had && had.text === text && had.senderName === e.senderName && (had.emotes || e.content.type !== 'text' || !e.content.html?.includes('data-mx-emoticon'))) continue;
		const html = e.content.type === 'text' ? e.content.html : undefined;
		const hit: Hit = { roomId, eventId: e.eventId!, senderId: e.senderId, senderName: e.senderName, senderAvatar: e.senderAvatar, ts: e.ts, text, emotes: emotesIn(html) };
		map.set(hit.eventId, { ...hit, plain: fold(text) });
		const iv = crypto.getRandomValues(new Uint8Array(12));
		puts.push({ id: hit.eventId, iv, data: await crypto.subtle.encrypt({ name: 'AES-GCM', iv }, k, enc.encode(JSON.stringify(hit))) });
	}
	await write('docs', puts, deletes).catch((e) => console.warn('[search] write failed', e));
}

// ---------------------------------------------------------------------------------------------
// Reading chats in the background
// ---------------------------------------------------------------------------------------------

/** Chats to read: a quick look at each one's latest first, then each one's three months. */
const queue: { roomId: string; deep: boolean }[] = [];
let reading = false;

function want(roomId: string, deep = true) {
	if (!queue.some((q) => q.roomId === roomId && q.deep === deep)) queue.push({ roomId, deep });
	void read();
}

async function read() {
	if (reading) return;
	reading = true;
	const g = generation;
	try {
		while (queue.length && g === generation) {
			const { roomId, deep } = queue.shift()!;
			// An open chat's timeline adds its own messages as they come.
			if (openRooms.has(roomId) && done.has(roomId)) continue;
			await readRoom(roomId, deep).catch((e) => console.warn('[search] reading', roomId, e));
			// Room for everything else the worker does.
			await new Promise((r) => setTimeout(r, 50));
		}
	} finally {
		reading = false;
	}
}

/** The chat's latest messages, then back until what's indexed already, or three months. */
async function readRoom(roomId: string, deep: boolean) {
	const map = await load();
	const timeline = await historyTimeline(roomId);
	const items: TItem[] = [];
	let first: () => void = () => {};
	const arrived = new Promise<void>((r) => (first = r));
	const me = ctx.userId ?? '';
	const h = await timeline.addListener({
		onUpdate(diffs: TimelineDiff[]) {
			applyOps(items, diffs.map((d) => listOp(d, (v: TimelineItemInterface) => timelineItem(v, me))));
			first();
		}
	});
	try {
		await Promise.race([arrived, new Promise((r) => setTimeout(r, 3000))]);
		const known = done.has(roomId);
		const since = Date.now() - BACK;
		// Saved as each page comes, so a reload part-way through keeps what was read.
		await indexItems(roomId, items);
		if (!deep) return;
		for (let pages = 0; pages < MAX / 50; pages++) {
			const events = items.filter((i): i is TEvent => i.kind === 'event');
			const oldest = events[0];
			// Back as far as it was read before, or three months, or the chat's start.
			if (oldest && (oldest.ts < since || (known && oldest.eventId && map.has(oldest.eventId)))) break;
			if (events.length >= MAX) break;
			const start = await timeline.paginateBackwards(50);
			await indexItems(roomId, items);
			if (start) break;
		}
		if (!known) {
			done.add(roomId);
			await write('rooms', [{ roomId, done: true }]);
		}
	} finally {
		h.cancel();
	}
}

whenReady(() => {
	// Once the list is in: every chat not read yet, most recent first, then each as it changes.
	const start = () => {
		// The chats talked in most recently first: what's searched for is most likely there.
		const rooms = knownRooms()
			.filter((r) => r.membership === 'joined' && !r.isSpace)
			.sort((a, b) => (b.latest?.ts ?? 0) - (a.latest?.ts ?? 0));
		if (!rooms.length) return void setTimeout(start, 2000);
		load()
			.then(() => {
				// What each has loaded already, at once; then back through each, a chat at a time.
				for (const r of rooms) want(r.id, false);
				for (const r of rooms) if (!done.has(r.id)) want(r.id);
			})
			.catch(() => {});
	};
	setTimeout(start, 1000);
});

const newest = new Map<string, number>();
let watching = false;
// Registered at sign-in rather than here: rooms.ts imports this module (through timeline.ts)
// before its own state exists.
whenReady(() => {
	if (watching) return;
	watching = true;
	watchSummaries((s: RoomSummary) => {
		if (s.membership !== 'joined' || s.isSpace || !s.latest) return;
		const before = newest.get(s.id);
		newest.set(s.id, s.latest.ts);
		if (before !== undefined && s.latest.ts > before && !openRooms.has(s.id)) want(s.id);
	});
});

whenStopped(() => {
	generation++;
	docs = undefined;
	loading = undefined;
	db?.then((d) => d.close()).catch(() => {});
	db = undefined;
	key = undefined;
	done = new Set();
	queue.length = 0;
	newest.clear();
});

// ---------------------------------------------------------------------------------------------
// Searching
// ---------------------------------------------------------------------------------------------

handle('searchMessages', async (a: { term: string; roomId?: string; limit?: number }): Promise<Hit[]> => {
	const words = fold(a.term).split(/\s+/).filter(Boolean);
	if (!words.length) return [];
	const map = await load();
	const scored: { d: Doc; score: number }[] = [];
	for (const d of map.values()) {
		if (a.roomId && d.roomId !== a.roomId) continue;
		let score = 0;
		for (const w of words) {
			const at = d.plain.indexOf(w);
			if (at < 0) {
				score = -1;
				break;
			}
			// A word that starts there counts for more than one found inside another.
			const start = at === 0 || !/[\p{L}\p{N}]/u.test(d.plain[at - 1]);
			score += start ? 2 : 1;
		}
		if (score > 0) scored.push({ d, score });
	}
	scored.sort((x, y) => y.score - x.score || y.d.ts - x.d.ts);
	return scored.slice(0, a.limit ?? 100).map(({ d }) => ({ roomId: d.roomId, eventId: d.eventId, senderId: d.senderId, senderName: d.senderName, senderAvatar: d.senderAvatar, ts: d.ts, text: d.text, emotes: d.emotes }));
});
