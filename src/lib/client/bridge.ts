// The UI's end of the worker protocol: typed requests and topic subscriptions.

import { applyOps, type Api, type ApiArg, type ApiMethod, type FromBroker, type FromEngine, type FromWorker, type TimelineEvent, type ToBroker, type ToEngine, type TopicData, type ToWorker } from '#lib/protocol.ts';

type Port = { postMessage(m: ToWorker, t?: Transferable[]): void };

let port: Port | undefined;
let connected: () => void;
const whenConnected = new Promise<void>((r) => (connected = r));
let nextId = 1;
const pending = new Map<number, { resolve: (v: unknown) => void; reject: (e: Error) => void; method: ApiMethod; at: number }>();
const listeners = new Map<string, Set<(data: any) => void>>();
/** What a listener joining a topic late gets: its state as of the latest event. */
const lastEvent = new Map<string, unknown>();

/**
 * A timeline's events are a snapshot and then changes to it, so the state a late listener
 * needs (a room opened after hovering it warmed the timeline) is the snapshot with every change
 * since applied, not the last change. Kept as a copy of its own: the listeners' arrays aren't
 * touched.
 */
function latest(topic: string, data: unknown, last: unknown): unknown {
	if (!topic.startsWith('timeline:')) return data;
	const ev = data as TimelineEvent;
	if (ev.kind === 'snapshot') return { ...ev, items: ev.items.slice() };
	const was = last as Extract<TimelineEvent, { kind: 'snapshot' }> | undefined;
	if (!was) return undefined;
	if (ev.kind === 'diff') applyOps(was.items, ev.ops);
	else was.pagination = ev.state;
	return was;
}

function replay(topic: string, last: unknown): unknown {
	if (!topic.startsWith('timeline:')) return last;
	const was = last as Extract<TimelineEvent, { kind: 'snapshot' }>;
	return { ...was, items: was.items.slice() };
}

export const tabId = crypto.randomUUID();

// The app can be on screen before the worker is: painted from what this device remembers
// (cache.ts) while the engine loads and restores the session. Until the session is ready, a
// room's topics are held here (the worker can't open a room before it has a client) and so
// are requests that need the client: they go once it's ready, instead of failing.

/** Topics the worker serves from the start. */
const EARLY = new Set(['session', 'crypto', 'verification', 'rooms', 'spaces', 'notify']);
/** Requests that don't need a signed-in client. */
const UNGATED = new Set<ApiMethod>(['discover', 'startOAuth', 'finishOAuth', 'abortOAuth', 'loginPassword', 'logout', 'tabFocus']);
let ready = false;
let waiting: (() => void)[] = [];
/** Subscribed here, not yet sent to the worker. */
const held = new Set<string>();

function sendSub(topic: string) {
	if (!port || (!ready && !EARLY.has(topic.split(':')[0]))) return void held.add(topic);
	port.postMessage({ t: 'sub', topic });
}

function setReady(now: boolean) {
	if (now === ready) return;
	ready = now;
	if (!now) return;
	for (const topic of [...held]) {
		held.delete(topic);
		sendSub(topic);
	}
	for (const go of waiting.splice(0)) go();
}

function onMessage(ev: MessageEvent<FromWorker>) {
	const msg = ev.data;
	switch (msg.t) {
		case 'res': {
			const p = pending.get(msg.id);
			if (!p) return;
			pending.delete(msg.id);
			if (msg.ok) p.resolve(msg.value);
			else p.reject(new Error(msg.error));
			return;
		}
		case 'ev': {
			if (msg.topic === 'session') {
				const status = (msg.data as { status?: string }).status;
				setReady(status === 'ready');
				if (status !== 'restoring' && status !== 'booting') notReadySince = 0;
				else notReadySince ||= Date.now();
			}
			const last = latest(msg.topic, msg.data, lastEvent.get(msg.topic));
			if (last === undefined) lastEvent.delete(msg.topic);
			else lastEvent.set(msg.topic, last);
			for (const fn of listeners.get(msg.topic) ?? []) fn(msg.data);
			return;
		}
		case 'log':
			console[msg.level]('[worker]', msg.message);
			return;
		case 'fatal':
			// The tab running it starts another (told by its worker); every tab gets a new channel.
			return;
		case 'pong':
			answered = Date.now();
			heard = true;
			return;
		case 'reload':
			// Not under someone's eyes: what they're writing isn't kept.
			if (document.hidden) location.reload();
			else document.addEventListener('visibilitychange', () => location.reload(), { once: true });
	}
}

// ---------------------------------------------------------------------------------------------
// The engine. It runs in one tab's dedicated worker (its store needs OPFS's sync access handles,
// which only a dedicated worker has): the tab holding the engine lock, which every tab of this
// version waits for in turn. A SharedWorker, the broker, gives each tab a channel to it, and a
// new one when another tab takes it over (the one running it closed, or its engine broke).
// Where there's no SharedWorker (Chrome on Android), only the tab holding the lock has Chat.
// ---------------------------------------------------------------------------------------------

/** This version's: each version runs its own engine (they hand the store over: session.ts). */
const ENGINE_LOCK = `chat-engine:${new URL('../worker/index.ts', import.meta.url).pathname}`;
let broker: MessagePort | undefined;
/** The engine's worker, when this tab runs it. */
let engine: Worker | undefined;

function toBroker(m: ToBroker) {
	broker?.postMessage(m);
}

/** Talks to the engine over `next` from now on: what was asked of the last channel is asked again. */
function attach(next: MessagePort) {
	if (port) {
		(port as MessagePort).postMessage({ t: 'bye' });
		(port as MessagePort).close();
	}
	answered = Date.now();
	heard = false;
	notReadySince = 0;
	next.onmessage = onMessage;
	next.start();
	port = next;
	ready = false;
	for (const [id, p] of pending) {
		pending.delete(id);
		p.reject(new Error('The connection to the client restarted'));
	}
	next.postMessage({ t: 'hello', tabId });
	next.postMessage({ t: 'ping' });
	for (const topic of listeners.keys()) sendSub(topic);
	for (const topic of [...held]) {
		held.delete(topic);
		sendSub(topic);
	}
}

/** Starts this tab's engine (again), and has every tab connect to it. */
function spawn() {
	engine?.terminate();
	engine = new Worker(new URL('../worker/index.ts', import.meta.url), { type: 'module', name: 'chat-engine' });
	engine.onmessage = (e: MessageEvent<FromEngine>) => e.data.t === 'fatal' && respawn(e.data.reason);
	engine.onerror = (e) => console.error('[bridge] engine error', e);
	if (broker) toBroker({ t: 'leader', tabId });
	else {
		const { port1, port2 } = new MessageChannel();
		engine.postMessage({ t: 'connect' } satisfies ToEngine, [port2]);
		attach(port1);
	}
}

/** Restarts, recently: an engine that keeps breaking is left broken rather than spun forever. */
const restarts: number[] = [];

function respawn(reason: string) {
	const now = Date.now();
	while (restarts.length && now - restarts[0] > 10 * 60_000) restarts.shift();
	if (restarts.length >= 5) return console.error('[bridge] the engine keeps breaking; not restarting it again', reason);
	restarts.push(now);
	console.warn('[bridge] the engine broke; starting another:', reason);
	spawn();
}

/** The engine is stuck or gone: its tab starts another (this one, or through the broker). */
function restart(reason: string) {
	if (engine) return respawn(reason);
	toBroker({ t: 'respawn', reason });
}

// ---------------------------------------------------------------------------------------------
// Watchdog. Whatever stalls the engine (hung on a lock or a dead connection, its thread stuck, a
// client that never finishes restoring), this tab would otherwise sit on what it remembered,
// every request waiting, until it's reloaded. Instead the engine is started over.
// ---------------------------------------------------------------------------------------------

/** When the engine last answered a ping (or was connected), and whether it has yet. */
let answered = 0;
let heard = false;
/** Since when it has been restoring a session (0: it isn't). */
let notReadySince = 0;
/** Silent this long, the engine's thread is stuck. Its first answer can wait on its download. */
const SILENT = 30_000;
const FIRST = 120_000;
/** Restoring this long (the engine's download included, on a slow link), it never will. */
const RESTORING = 120_000;
/** Asked this long ago and not answered: these are always answered well before (they time out). */
const UNANSWERED: Partial<Record<ApiMethod, number>> = { paginate: 120_000, members: 300_000 };

function watch() {
	let wasHidden = true;
	setInterval(() => {
		if (!port || document.hidden) return void (wasHidden = true);
		const now = Date.now();
		// A hidden tab's timers are slowed, and a sleeping machine's stop: time spent so doesn't count.
		if (wasHidden) {
			wasHidden = false;
			answered = now;
			if (notReadySince) notReadySince = now;
			for (const p of pending.values()) p.at = Math.max(p.at, now);
		}
		port.postMessage({ t: 'ping' });
		if (now - answered > (heard ? SILENT : FIRST)) {
			answered = now;
			return restart('it stopped answering');
		}
		if (notReadySince && now - notReadySince > RESTORING) return ask('its session never finished restoring');
		for (const p of pending.values()) {
			const limit = UNANSWERED[p.method];
			if (limit && now - p.at > limit) return ask(`${p.method} was never answered`);
		}
	}, 5000);
	document.addEventListener('visibilitychange', () => document.hidden && (wasHidden = true));
}

/** Have the engine close and another start (it answers pings, so it can hear this). */
function ask(reason: string) {
	console.warn('[bridge] the engine is stuck:', reason);
	notReadySince = 0;
	for (const p of pending.values()) p.at = Infinity;
	port?.postMessage({ t: 'restart', reason });
}

/** Connect to the engine. Resolves to false if another tab has it (no SharedWorker). */
export async function connect(): Promise<boolean> {
	if (port) return true;
	if (import.meta.env.VITE_DEMO === '1') {
		port = (await import('#lib/demo/demo.ts')).createDemoPort(onMessage);
		for (const topic of [...held]) {
			held.delete(topic);
			sendSub(topic);
		}
		connected();
		return true;
	}
	// A lock named after this tab, held while it lives: the broker and the engine wait on it to
	// notice the tab has gone, even if it never said goodbye.
	navigator.locks.request(`tab:${tabId}`, () => new Promise(() => {}));
	window.addEventListener('pagehide', (e) => {
		if (!e.persisted) port?.postMessage({ t: 'bye' });
	});
	if (typeof SharedWorker !== 'undefined') {
		const w = new SharedWorker(new URL('../worker/broker.ts', import.meta.url), { type: 'module', name: 'chat-broker' });
		broker = w.port;
		broker.onmessage = (e: MessageEvent<FromBroker>) => {
			const msg = e.data;
			if (msg.t === 'port') return attach(e.ports[0]);
			if (msg.t === 'connect') return engine?.postMessage({ t: 'connect' } satisfies ToEngine, [e.ports[0]]);
			if (msg.t === 'respawn') return respawn(msg.reason);
		};
		broker.start();
		toBroker({ t: 'join', tabId });
		// Every tab waits its turn to run the engine; the lock is held for the tab's lifetime (which
		// also keeps the browser from freezing the tab, and with it the engine, in the background).
		navigator.locks.request(ENGINE_LOCK, () => {
			spawn();
			return new Promise(() => {});
		});
		watch();
		connected();
		return true;
	}
	const got = await new Promise<boolean>((resolve) => {
		navigator.locks.request(ENGINE_LOCK, { ifAvailable: true }, (lock) => {
			resolve(!!lock);
			return lock ? new Promise(() => {}) : undefined;
		});
	});
	if (!got) return false;
	spawn();
	watch();
	connected();
	return true;
}

function transferablesOf(arg: unknown): Transferable[] {
	if (arg instanceof ArrayBuffer) return [arg];
	if (arg && typeof arg === 'object') {
		const out: Transferable[] = [];
		for (const v of Object.values(arg)) {
			if (v instanceof ArrayBuffer) out.push(v);
			else if (v && typeof v === 'object' && (v as { data?: unknown }).data instanceof ArrayBuffer) out.push((v as { data: ArrayBuffer }).data);
		}
		return out;
	}
	return [];
}

/** A plain copy: reactive state proxies can't be posted to the worker. Buffers pass as they are. */
function plain(v: unknown): unknown {
	if (v === null || typeof v !== 'object' || v instanceof ArrayBuffer || ArrayBuffer.isView(v) || v instanceof Blob) return v;
	if (Array.isArray(v)) return v.map(plain);
	const out: Record<string, unknown> = {};
	for (const k of Object.keys(v)) out[k] = plain((v as Record<string, unknown>)[k]);
	return out;
}

async function call<M extends ApiMethod>(method: M, arg: ApiArg<M>): Promise<Awaited<ReturnType<Api[M]>>> {
	// Copied now: the caller's state may change while this waits.
	arg = plain(arg) as ApiArg<M>;
	if (!port) await whenConnected;
	if (!ready && !UNGATED.has(method)) await new Promise<void>((r) => waiting.push(r));
	const id = nextId++;
	return new Promise<Awaited<ReturnType<Api[M]>>>((resolve, reject) => {
		pending.set(id, { resolve: resolve as (v: unknown) => void, reject, method, at: Date.now() });
		port!.postMessage({ t: 'req', id, method, arg }, transferablesOf(arg));
	});
}

/** Typed proxy: `sdk.send({...})`. */
type Caller<M extends ApiMethod> = (...args: Parameters<Api[M]>) => Promise<Awaited<ReturnType<Api[M]>>>;
export const sdk = new Proxy({} as { [M in ApiMethod]: Caller<M> }, {
	get: (_, method: string) => (arg: unknown) => call(method as ApiMethod, arg as never)
});

/** Subscribe to a topic. The current state arrives straight away if the worker has it. */
export function subscribe<K extends string>(topic: K, fn: (data: TopicData<K>) => void): () => void {
	let set = listeners.get(topic);
	if (!set) {
		set = new Set();
		listeners.set(topic, set);
	}
	const first = set.size === 0;
	set.add(fn);
	if (first) sendSub(topic);
	else if (lastEvent.has(topic))
		queueMicrotask(() => {
			// Unless it left again, or the state went (the worker restarted) in the meantime.
			if (set.has(fn) && lastEvent.has(topic)) fn(replay(topic, lastEvent.get(topic)) as TopicData<K>);
		});
	return () => {
		set!.delete(fn);
		if (set!.size === 0) {
			listeners.delete(topic);
			lastEvent.delete(topic);
			if (!held.delete(topic)) port?.postMessage({ t: 'unsub', topic });
		}
	};
}
