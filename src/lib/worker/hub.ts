// Connects tabs to the engine. Every tab gets a port; requests are dispatched to the API and
// events go to the ports subscribed to their topic.
//
// A topic is reference-counted across tabs: the first subscriber starts it (e.g. opens a
// timeline), the last one to leave stops it. The latest event of a topic is kept so a tab
// that subscribes late, or a second tab, gets the current state straight away.

import type { ApiMethod, FromWorker, ToWorker } from '#lib/protocol.ts';

type Handler = (arg: any, peer: Peer) => unknown;

/** Starts a topic on its first subscriber; returns the function that stops it. */
type TopicStarter = (topic: string, rest: string) => (() => void) | void | Promise<(() => void) | void>;

export class Peer {
	topics = new Set<string>();
	tabId = '';
	constructor(public port: MessagePort | Worker | DedicatedWorkerGlobalScope) {}
	post(message: FromWorker, transfer: Transferable[] = []) {
		(this.port as MessagePort).postMessage(message, transfer);
	}
}

class Topic {
	subscribers = new Set<Peer>();
	stop?: () => void;
	starting?: Promise<void>;
	/** Failed to start: when it tries again, and how many times it has. */
	retry?: ReturnType<typeof setTimeout>;
	failures = 0;
	/** Latest snapshot, replayed to new subscribers: as it is, or made when one comes. */
	last?: unknown | (() => unknown);
	constructor(public name: string) {}
}

const handlers = new Map<string, Handler>();
let onRestart: (reason: string) => void = () => {};
/** What a tab's `restart` does (index.ts: close, and have the tabs start another worker). */
export function whenAskedToRestart(fn: (reason: string) => void) {
	onRestart = fn;
}
const starters = new Map<string, TopicStarter>();
/** Topics kept running for a while after their last subscriber leaves, by prefix. */
const lingers = new Map<string, { ms: number; max: number; only?: (rest: string) => boolean }>();
/** Topics kept running with nobody subscribed, oldest first, and when they stop. */
const lingering = new Map<string, ReturnType<typeof setTimeout>>();
const topics = new Map<string, Topic>();
const peers = new Set<Peer>();

export function handle<M extends ApiMethod>(method: M, fn: Handler) {
	handlers.set(method, fn);
}

/**
 * Register how to start topics named `prefix` or `prefix:<rest>`. With `linger`, a topic keeps
 * running for `ms` after its last subscriber leaves (at most `max` of them at once), so coming
 * back to it is instant: its snapshot is still there and still current.
 */
export function topicStarter(prefix: string, start: TopicStarter, linger?: { ms: number; max: number; only?: (rest: string) => boolean }) {
	starters.set(prefix, start);
	if (linger) lingers.set(prefix, linger);
}

/** Send an event on a topic. `snapshot` events replace what late subscribers get. */
export function emit(topic: string, data: unknown, opts: { snapshot?: boolean; transfer?: Transferable[] } = {}) {
	let t = topics.get(topic);
	if (opts.snapshot !== false) {
		if (!t) {
			t = new Topic(topic);
			topics.set(topic, t);
		}
		t.last = data;
	}
	if (!t) return;
	for (const peer of t.subscribers) peer.post({ t: 'ev', topic, data }, opts.transfer ?? []);
}

/** Send to subscribers without replacing the snapshot (for diffs). */
export function emitDelta(topic: string, data: unknown) {
	const t = topics.get(topic);
	if (!t) return;
	for (const peer of t.subscribers) peer.post({ t: 'ev', topic, data });
}

/**
 * Replace the stored snapshot without sending it (diffs already went out). A function makes it
 * when a subscriber comes, so a topic that changes often isn't copied out at each change.
 */
export function setSnapshot(topic: string, data: unknown | (() => unknown)) {
	let t = topics.get(topic);
	if (!t) {
		t = new Topic(topic);
		topics.set(topic, t);
	}
	t.last = data;
}

export function snapshot(topic: string): unknown {
	const last = topics.get(topic)?.last;
	return typeof last === 'function' ? last() : last;
}

export function hasSubscribers(topic: string) {
	return (topics.get(topic)?.subscribers.size ?? 0) > 0;
}

export function broadcast(msg: FromWorker) {
	for (const peer of peers) peer.post(msg);
}

async function subscribe(peer: Peer, name: string) {
	if (peer.topics.has(name)) return;
	peer.topics.add(name);
	const parked = lingering.get(name);
	if (parked !== undefined) {
		clearTimeout(parked);
		lingering.delete(name);
	}
	let t = topics.get(name);
	if (!t) {
		t = new Topic(name);
		topics.set(name, t);
	}
	t.subscribers.add(peer);
	if (t.last !== undefined) peer.post({ t: 'ev', topic: name, data: snapshot(name) });
	if (t.subscribers.size === 1 && !t.stop && !t.starting && t.retry === undefined) start(t);
}

/**
 * Start a topic for its subscribers. One that fails to start (a room the client doesn't know
 * yet, a request that failed) tries again while anyone is still waiting on it, rather than
 * leaving them waiting for good.
 */
function start(topic: Topic) {
	const [prefix, ...rest] = topic.name.split(':');
	const starter = starters.get(prefix);
	if (!starter) return;
	topic.starting = (async () => {
		let failed = false;
		try {
			const stop = await starter(topic.name, rest.join(':'));
			if (stop) topic.stop = stop;
			topic.failures = 0;
		} catch (e) {
			failed = true;
			topic.failures++;
			console.error(`[hub] starting ${topic.name} failed (${topic.failures})`, e);
		} finally {
			topic.starting = undefined;
		}
		// Everyone may have left while it started.
		if (topic.subscribers.size === 0) return release(topic);
		if (failed && topics.get(topic.name) === topic) {
			topic.retry = setTimeout(() => {
				topic.retry = undefined;
				if (topic.subscribers.size > 0 && !topic.stop && !topic.starting && topics.get(topic.name) === topic) start(topic);
			}, Math.min(10_000, 500 * 2 ** (topic.failures - 1)));
		}
	})();
}

function release(t: Topic) {
	if (t.starting) return; // released once it has started
	clearTimeout(t.retry);
	t.retry = undefined;
	t.failures = 0;
	try {
		t.stop?.();
	} catch (e) {
		console.error(`[hub] stopping ${t.name} failed`, e);
	}
	t.stop = undefined;
	// Global topics keep their snapshot; per-room topics are dropped entirely (unless a new
	// topic of that name has taken this one's place).
	if (t.name.includes(':') && topics.get(t.name) === t) topics.delete(t.name);
}

function unsubscribe(peer: Peer, name: string) {
	peer.topics.delete(name);
	const t = topics.get(name);
	if (!t) return;
	t.subscribers.delete(peer);
	const [prefix, ...rest] = name.split(':');
	if (t.subscribers.size !== 0 || !starters.has(prefix)) return;
	const linger = lingers.get(prefix);
	if (!linger || (linger.only && !linger.only(rest.join(':')))) return release(t);
	lingering.set(
		name,
		setTimeout(() => {
			lingering.delete(name);
			if (t.subscribers.size === 0) release(t);
		}, linger.ms)
	);
	// Over the limit: the one left longest ago stops now.
	const mine = [...lingering.keys()].filter((n) => n.startsWith(`${prefix}:`));
	for (const old of mine.slice(0, Math.max(0, mine.length - linger.max))) {
		clearTimeout(lingering.get(old));
		lingering.delete(old);
		const o = topics.get(old);
		if (o && o.subscribers.size === 0) release(o);
	}
}

function disconnect(peer: Peer) {
	if (!peers.delete(peer)) return;
	for (const name of [...peer.topics]) unsubscribe(peer, name);
}

/** Transferable buffers inside a result, so big media isn't copied. */
function transferables(value: unknown): Transferable[] {
	if (value instanceof ArrayBuffer) return [value];
	if (value && typeof value === 'object') {
		const out: Transferable[] = [];
		for (const v of Object.values(value)) if (v instanceof ArrayBuffer) out.push(v);
		return out;
	}
	return [];
}

export function errorMessage(e: unknown): string {
	if (e && typeof e === 'object') {
		// uniffi errors are Errors named after their variant, with the details in `inner`.
		const any = e as { tag?: string; inner?: Record<string, unknown>; message?: string };
		if (any.inner && typeof any.inner === 'object') {
			// A server's refusal: its own words ("Wrong username or password"), not its code.
			const said = typeof any.inner.msg === 'string' ? any.inner.msg.replace(/^M_[A-Z_]+:\s*/, '').trim().replace(/\.$/, '') : '';
			if (said) return said;
			const detail = Object.values(any.inner).find((v) => typeof v === 'string' && v);
			if (detail) return String(detail);
		}
		if (any.message) return any.message;
		try {
			return JSON.stringify(e);
		} catch {}
	}
	return String(e);
}

export function connect(port: MessagePort | DedicatedWorkerGlobalScope) {
	const peer = new Peer(port);
	peers.add(peer);
	port.onmessage = async (ev: MessageEvent<ToWorker>) => {
		const msg = ev.data;
		switch (msg.t) {
			case 'hello':
				peer.tabId = msg.tabId;
				// The tab holds a lock named after itself for as long as it lives, so waiting for
				// that lock tells us when it's gone, even if it never said goodbye.
				navigator.locks?.request(`tab:${msg.tabId}`, () => disconnect(peer));
				return;
			case 'bye':
				disconnect(peer);
				return;
			case 'sub':
				return subscribe(peer, msg.topic);
			case 'unsub':
				return unsubscribe(peer, msg.topic);
			case 'ping':
				return peer.post({ t: 'pong' });
			case 'restart':
				return onRestart(msg.reason);
			case 'req': {
				const fn = handlers.get(msg.method);
				try {
					if (!fn) throw new Error(`Unknown method ${msg.method}`);
					const value = await fn(msg.arg, peer);
					peer.post({ t: 'res', id: msg.id, ok: true, value }, transferables(value));
				} catch (e) {
					console.error(`[hub] ${msg.method} failed`, e);
					peer.post({ t: 'res', id: msg.id, ok: false, error: errorMessage(e) });
				}
				return;
			}
		}
	};
	(port as MessagePort).start?.();
}
