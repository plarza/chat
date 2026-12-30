// The tab's way to the engine: requests, and what the screens watch. @aza/store's `Link` finds the
// tab that runs the worker, runs it when none does, and carries both over when that changes. Here
// is what's Chat's own: who's signed in, what may be asked twice, and a worker that hangs.
import workerUrl from '../worker/index.ts?worker&url';
import { Link } from '#store';
import { apply, decode } from '#store/rows';
import type { Api, ApiMethod, PaginationState, RoomSummary, SessionState, Space, TItem, TopicData, TopicKey } from '#lib/protocol.ts';
import { isList, item, readList, room, space, timelineState } from './rows.ts';

const demo = import.meta.env.VITE_DEMO === '1';

let failures: number[] = [];

/** Another worker, in place of one that broke. After five in ten minutes it's no accident. */
function start() {
	failures = failures.filter((at) => Date.now() - at < 600_000);
	if (failures.length >= 5) {
		deliver('session', { status: 'error', sync: 'terminated', syncing: false, error: 'Chat could not start. Reload to retry.' });
		return new Worker('data:text/javascript,', { type: 'module' });
	}
	failures.push(Date.now());
	return new Worker(workerUrl, { type: 'module', name: 'chat-engine' });
}

// Each version's tabs have a worker of their own; the store itself is handed from the older to
// the newer (worker/session.ts).
let link: Link | undefined;
export const tabId = () => link?.tab ?? '';

let session: SessionState | undefined;

/** What crosses: plain copies, taken now, and bytes as Blobs, which aren't copied from tab to worker. */
function pack(value: unknown): unknown {
	if (value instanceof ArrayBuffer) return new Blob([value]);
	if (!value || typeof value !== 'object' || ArrayBuffer.isView(value) || value instanceof Blob) return value;
	if (Array.isArray(value)) return value.map(pack);
	return Object.fromEntries(Object.entries(value).map(([k, v]) => [k, pack(v)]));
}

const PUBLIC = new Set<ApiMethod>(['discover', 'startOAuth', 'finishOAuth', 'abortOAuth', 'loginPassword', 'logout', 'tabFocus', 'ping']);
const identity = (s?: SessionState) => (s?.status === 'ready' ? `${s.userId} ${s.deviceId} ${s.homeserver}` : undefined);
/** Rises when the account does: an answer meant for the one before is nobody's. */
let account = 0;

async function request(method: ApiMethod, arg: unknown): Promise<unknown> {
	const packed = pack(arg);
	if (demo) return (await demoPort).call(method, packed);
	await connect();
	const asked = account;
	const value = await link!.call(method, { arg: packed, device: session?.status === 'ready' ? `${session.userId} ${session.deviceId}` : undefined });
	if (asked !== account && !PUBLIC.has(method)) throw new Error('Sign in to continue');
	return isList(method) ? readList(method, value as Uint8Array) : value;
}

type Method<M extends ApiMethod> = (...args: Parameters<Api[M]>) => Promise<Awaited<ReturnType<Api[M]>>>;
export const sdk = new Proxy({} as { [M in ApiMethod]: Method<M> }, {
	get: (_, method: ApiMethod) => (arg?: unknown) => request(method, arg)
});

// ---------------------------------------------------------------------------------------------
// What's watched: once per topic in this tab, however many parts of the page watch it
// ---------------------------------------------------------------------------------------------

interface Feed {
	listeners: Set<(value: any) => void>;
	latest?: unknown;
	stop(): void;
}
const feeds = new Map<string, Feed>();

/** Reads a topic's updates: what it shows after each. */
function reader(topic: string): (bytes: Uint8Array) => unknown {
	const name = topic.split(':')[0];
	if (name === 'session') return json;
	if (name === 'notify' || name === 'call') return (b) => new Batch(json(b) as unknown[]);
	if (name === 'timeline') {
		let state = { items: [] as TItem[], pagination: 'idle' as PaginationState, fullyRead: null as string | null };
		return (bytes) => {
			const { version, changes } = decode(bytes);
			if (version === 1) state = { items: [], pagination: 'idle', fullyRead: null };
			for (const c of changes) {
				if (c.view) state = { ...state, ...timelineState(c.rows.row(0)) };
				else {
					const items = state.items.slice();
					apply(items, c, item);
					state = { ...state, items };
				}
			}
			return state;
		};
	}
	// Which pages of a chat changed; -1: any of them.
	if (name === 'pages') return (bytes) => Array.from(decode(bytes).changes[0]?.rows ?? [], (r) => r.number(0));
	if (name === 'rooms') {
		let rooms: RoomSummary[] = [];
		let loaded = false;
		return (bytes) => {
			const { version, changes } = decode(bytes);
			const changed: RoomSummary[] = [];
			if (version === 1) rooms = [];
			for (const c of changes) {
				if (c.view) loaded = c.rows.row(0).number(0) === 1;
				else {
					rooms = rooms.slice();
					apply(rooms, c, (r) => (changed.push(room(r)), changed.at(-1)!));
				}
			}
			return { rooms, changed, loaded, first: version === 1 };
		};
	}
	if (name === 'spaces') {
		let list: Space[] = [];
		return (bytes) => {
			const { version, changes } = decode(bytes);
			list = version === 1 ? [] : list.slice();
			for (const c of changes) apply(list, c, space);
			return list;
		};
	}
	return (bytes) => JSON.parse(decode(bytes).changes[0].rows.text(0, 0));
}

/** Things that happened, each told once: not a state for whoever comes later. */
class Batch {
	constructor(readonly each: unknown[]) {}
}

const decoder = new TextDecoder();
const json = (bytes: Uint8Array): unknown => JSON.parse(decoder.decode(bytes));

function deliver(topic: string, value: unknown) {
	const feed = feeds.get(topic);
	if (topic === 'session') heard(value as SessionState);
	if (!feed) return;
	if (value instanceof Batch) return void value.each.forEach((v) => feed.listeners.forEach((fn) => fn(v)));
	feed.latest = value;
	for (const fn of feed.listeners) fn(value);
}

function heard(next: SessionState) {
	const [was, is] = [identity(session), identity(next)];
	const gone = next.status === 'signedOut' || next.status === 'error';
	if ((was && is && was !== is) || (gone && session && session.status !== next.status)) {
		account++;
		for (const feed of feeds.values()) feed.latest = undefined;
	}
	session = is || gone || !session ? next : { ...next, userId: next.userId ?? session.userId };
	if (next.reload) reload(next.later);
}

let reloading = false;
function reload(later = false) {
	if (reloading) return;
	reloading = true;
	const shown = () => document.visibilityState === 'visible' && location.reload();
	if (later) return document.addEventListener('visibilitychange', shown);
	if (document.hidden) location.reload();
	else document.addEventListener('visibilitychange', () => location.reload(), { once: true });
}

/** Followed in a hidden tab too: what it tells you of there, its title's count, a new version, a call. */
const UNSEEN = new Set<string>(['notify', 'rooms', 'session', 'call']);

export function subscribe<K extends TopicKey>(topic: K, listener: (value: TopicData<K>) => void) {
	let feed = feeds.get(topic);
	if (!feed) {
		feed = { listeners: new Set(), stop: () => {} };
		feeds.set(topic, feed);
		const made = feed;
		const open = async () => {
			if (demo) return (await demoPort).watch(topic, (v) => feeds.get(topic) === made && deliver(topic, v));
			await connect();
			if (feeds.get(topic) !== made) return () => {};
			const read = reader(topic);
			const live = link!.live(
				topic,
				(bytes) => feeds.get(topic) === made && deliver(topic, read(bytes)),
				() => {},
				{ hidden: UNSEEN.has(topic.split(':')[0]) }
			);
			return () => live.stop();
		};
		void open().then((stop) => (feeds.get(topic) === made ? (made.stop = stop) : stop()));
	}
	const mine = feed;
	const listen = (value: any) => listener(value);
	mine.listeners.add(listen);
	const last = mine.latest;
	if (last !== undefined) queueMicrotask(() => mine.listeners.has(listen) && mine.latest === last && listen(last));
	return () => {
		if (!mine.listeners.delete(listen) || mine.listeners.size) return;
		feeds.delete(topic);
		mine.stop();
	};
}

// ---------------------------------------------------------------------------------------------
// The worker
// ---------------------------------------------------------------------------------------------

const demoPort = demo ? import('#lib/demo/demo.ts').then((m) => m.demo) : (undefined as never);
const PATIENCE = 16_384;

/** A worker that hangs answers nothing, and no error says so: asked now and then while someone looks. */
function watchOver() {
	const look = async () => {
		if (document.hidden) return;
		const answered = await Promise.race([link!.call('ping', {}).then(() => true, () => true), new Promise((r) => setTimeout(r, PATIENCE, false))]);
		// A page asleep all that while says nothing about the worker.
		if (!answered && !document.hidden) link!.restart();
	};
	setInterval(look, PATIENCE * 2);
	document.addEventListener('visibilitychange', () => void look());
}

let joining: Promise<boolean> | undefined;
export function connect(): Promise<boolean> {
	return (joining ??= (async () => {
		if (demo) return true;
		const { pathname, search } = new URL(workerUrl, location.href);
		link = new Link(`chat:${pathname}${search}`, start);
		watchOver();
		await link.up;
		return true;
	})());
}
