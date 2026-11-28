// The UI's end of the worker protocol: typed requests and topic subscriptions.

import type { Api, ApiArg, ApiMethod, FromWorker, TopicData, ToWorker } from '#lib/protocol.ts';

type Port = { postMessage(m: ToWorker, t?: Transferable[]): void };

let port: Port | undefined;
let nextId = 1;
const pending = new Map<number, { resolve: (v: unknown) => void; reject: (e: Error) => void }>();
const listeners = new Map<string, Set<(data: any) => void>>();
const lastEvent = new Map<string, unknown>();

export const tabId = crypto.randomUUID();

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
			lastEvent.set(msg.topic, msg.data);
			for (const fn of listeners.get(msg.topic) ?? []) fn(msg.data);
			return;
		}
		case 'log':
			console[msg.level]('[worker]', msg.message);
	}
}

function createWorker(): Port {
	if (typeof SharedWorker !== 'undefined') {
		const w = new SharedWorker(new URL('../worker/index.ts', import.meta.url), { type: 'module', name: 'matrix' });
		w.port.onmessage = onMessage;
		w.port.start();
		w.onerror = (e) => console.error('[bridge] worker error', e);
		return w.port;
	}
	// No SharedWorker (Chrome on Android): one dedicated worker, in the tab holding the lock.
	const w = new Worker(new URL('../worker/index.ts', import.meta.url), { type: 'module', name: 'matrix' });
	w.onmessage = onMessage;
	return w;
}

/** Connect to the worker. Resolves to false if another tab owns the client (no SharedWorker). */
export async function connect(): Promise<boolean> {
	if (port) return true;
	if (import.meta.env.VITE_DEMO === '1') {
		port = (await import('#lib/demo/demo.ts')).createDemoPort(onMessage);
		return true;
	}
	if (typeof SharedWorker === 'undefined' && navigator.locks) {
		const got = await new Promise<boolean>((resolve) => {
			navigator.locks.request('matrix-client', { ifAvailable: true }, (lock) => {
				resolve(!!lock);
				// Hold the lock for the tab's lifetime.
				return lock ? new Promise(() => {}) : undefined;
			});
		});
		if (!got) return false;
	}
	port = createWorker();
	// Hold a lock named after this tab; the worker waits on it to notice the tab closing.
	navigator.locks?.request(`tab:${tabId}`, () => new Promise(() => {}));
	port.postMessage({ t: 'hello', tabId });
	window.addEventListener('pagehide', (e) => {
		if (!e.persisted) port?.postMessage({ t: 'bye' });
	});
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

export function call<M extends ApiMethod>(method: M, arg: ApiArg<M>): Promise<Awaited<ReturnType<Api[M]>>> {
	if (!port) return Promise.reject(new Error('Not connected'));
	arg = plain(arg) as ApiArg<M>;
	const id = nextId++;
	return new Promise((resolve, reject) => {
		pending.set(id, { resolve: resolve as (v: unknown) => void, reject });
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
	if (first) port?.postMessage({ t: 'sub', topic });
	else if (lastEvent.has(topic)) queueMicrotask(() => fn(lastEvent.get(topic) as TopicData<K>));
	return () => {
		set!.delete(fn);
		if (set!.size === 0) {
			listeners.delete(topic);
			lastEvent.delete(topic);
			port?.postMessage({ t: 'unsub', topic });
		}
	};
}
