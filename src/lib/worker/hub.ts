// One live subscription per topic across all tabs. Pending start, active use,
// optional warm retention and disposal share the same cancellation signal.
import type { ApiMethod, FromWorker, ToWorker } from '#lib/protocol.ts';

type Host = MessagePort | DedicatedWorkerGlobalScope;
type Stop = () => void;
type Start = (topic: string, key: string, signal: AbortSignal) => void | Stop | Promise<void | Stop>;
type Retention = { ms: number; max: number; only?: (key: string) => boolean };
type Registration = { start: Start; keep?: Retention; warm: Set<Channel> };
type Handler = (input: any, peer: Peer) => unknown;

const routes = new Map<string, Registration>();
const methods = new Map<string, Handler>();
const channels = new Map<string, Channel>();
const peers = new Set<Peer>();
let restart = (_reason: string) => {};

export function handle(method: ApiMethod, fn: Handler) { methods.set(method, fn); }
export function whenAskedToRestart(fn: (reason: string) => void) { restart = fn; }
export function topicStarter(prefix: string, start: Start, keep?: Retention) {
	routes.set(prefix, { start, keep, warm: new Set() });
}

class Channel {
	readonly audience = new Set<Peer>();
	readonly key: string;
	readonly route?: Registration;
	private lifetime?: AbortController;
	private timer?: ReturnType<typeof setTimeout>;
	private attempts = 0;
	private starting = false;
	private stop?: Stop;
	private version = 0;
	value?: unknown;

	constructor(readonly name: string) {
		const split = name.indexOf(':');
		this.key = split === -1 ? '' : name.slice(split + 1);
		this.route = routes.get(split === -1 ? name : name.slice(0, split));
	}

	read() { return typeof this.value === 'function' ? this.value() : this.value; }

	join(peer: Peer) {
		if (this.audience.has(peer)) return;
		if (this.route?.warm.delete(this)) clearTimeout(this.timer);
		this.audience.add(peer);
		peer.subscriptions.add(this);
		if (this.value !== undefined) peer.send({ t: 'ev', topic: this.name, data: this.read() });
		if (this.route && !this.lifetime) {
			this.lifetime = new AbortController();
			void this.open(this.route, this.lifetime.signal);
		}
	}

	private async open(route: Registration, signal: AbortSignal) {
		const version = ++this.version;
		this.starting = true;
		try {
			const stop = await route.start(this.name, this.key, signal);
			if (signal.aborted || version !== this.version) { stop?.(); return; }
			this.stop = stop || undefined;
			this.attempts = 0;
		} catch (error) {
			if (signal.aborted || version !== this.version) return;
			if (!this.audience.size) return this.dispose();
			if (this.attempts === 0) console.warn('[hub] subscription failed', this.name, errorMessage(error));
			this.timer = setTimeout(() => void this.open(route, signal), Math.min(10_000, 250 * 2 ** this.attempts++));
		} finally {
			if (version === this.version) this.starting = false;
		}
	}

	leave(peer: Peer) {
		peer.subscriptions.delete(this);
		if (!this.audience.delete(peer) || this.audience.size) return;
		const route = this.route;
		if (!route && !this.key) return;
		const policy = route?.keep;
		if (!route || !policy || this.starting || this.attempts || (policy.only && !policy.only(this.key))) return this.dispose();
		route.warm.add(this);
		this.timer = setTimeout(() => this.dispose(), policy.ms);
		while (route.warm.size > policy.max) route.warm.values().next().value!.dispose();
	}

	dispose() {
		if (channels.get(this.name) !== this) return;
		channels.delete(this.name);
		this.version++;
		clearTimeout(this.timer);
		this.route?.warm.delete(this);
		for (const peer of this.audience) peer.subscriptions.delete(this);
		this.audience.clear();
		this.lifetime?.abort();
		this.value = undefined;
		try { this.stop?.(); } catch (error) { console.warn('[hub] closing subscription', errorMessage(error)); }
	}

	publish(data: unknown, transfer?: Transferable[]) {
		if (!this.audience.size) return;
		const message: FromWorker = { t: 'ev', topic: this.name, data };
		// Ownership can move once. Earlier listeners receive ordinary clones.
		let left = this.audience.size;
		for (const peer of this.audience) peer.send(message, --left ? undefined : transfer);
	}
}

function channel(name: string) {
	let entry = channels.get(name);
	if (!entry) channels.set(name, entry = new Channel(name));
	return entry;
}

export function emit(topic: string, data: unknown, options: { snapshot?: boolean; transfer?: Transferable[] } = {}) {
	// Do not resurrect closed timelines or keep typing and call events forever.
	const target = channels.get(topic) ?? (!topic.includes(':') && options.snapshot !== false ? channel(topic) : undefined);
	if (!target) return;
	if (options.snapshot !== false) target.value = data;
	target.publish(data, options.snapshot === false ? options.transfer : undefined);
}
export function emitDelta(topic: string, data: unknown) { channels.get(topic)?.publish(data); }
export function setSnapshot(topic: string, value: unknown) {
	if (!topic.includes(':') || channels.has(topic)) channel(topic).value = value;
}
export function snapshot(topic: string) { return channels.get(topic)?.read(); }
export function hasSubscribers(topic: string) { return !!channels.get(topic)?.audience.size; }
export function resetStreams() {
	for (const stream of channels.values()) if (stream.key) stream.dispose();
}
export function broadcast(message: FromWorker) { for (const peer of peers) peer.send(message); }

export function errorMessage(error: unknown): string {
	if (typeof error !== 'object' || !error) return String(error);
	const { inner, message } = error as { inner?: Record<string, unknown>; message?: string };
	if (typeof inner?.msg === 'string' && inner.msg) return inner.msg.replace(/^M_[A-Z_]+:\s*/, '').replace(/\.$/, '');
	const text = inner && Object.values(inner).find((v) => typeof v === 'string' && v);
	if (text || message) return String(text || message);
	try { return JSON.stringify(error); } catch { return String(error); }
}

export class Peer {
	tabId = '';
	readonly subscriptions = new Set<Channel>();
	private closed = false;
	private readonly lifetime = new AbortController();
	constructor(private port: Host) {}

	send(message: FromWorker, transfer: Transferable[] = []) {
		if (!this.closed) (this.port as MessagePort).postMessage(message, transfer);
	}

	private close = () => {
		if (this.closed) return;
		this.closed = true;
		peers.delete(this);
		this.lifetime.abort();
		for (const stream of this.subscriptions) stream.leave(this);
		this.port.onmessage = null;
		if ('start' in this.port) this.port.close();
	};

	private async request({ id, method, arg }: Extract<ToWorker, { t: 'req' }>) {
		try {
			const handler = methods.get(method);
			if (!handler) throw new Error('Unsupported method ' + method);
			const value = await handler(arg, this);
			const buffers = value instanceof ArrayBuffer ? [value] :
				value && typeof value === 'object' && !Array.isArray(value) && !ArrayBuffer.isView(value) ?
					Array.from(new Set(Object.values(value).filter((x): x is ArrayBuffer => x instanceof ArrayBuffer))) : [];
			this.send({ t: 'res', ok: true, id, value }, buffers);
		} catch (error) {
			this.send({ t: 'res', ok: false, id, error: errorMessage(error) });
		}
	}

	receive = ({ data }: MessageEvent<ToWorker>) => {
		if (this.closed) return;
		switch (data.t) {
			case 'hello':
				if (this.tabId) return;
				this.tabId = data.tabId;
				void navigator.locks?.request('tab:' + data.tabId, { signal: this.lifetime.signal }, this.close)
					.catch((e) => { if (!this.closed) console.warn('[hub] tab lifetime', errorMessage(e)); });
				break;
			case 'bye': this.close(); break;
			case 'ping': this.send({ t: 'pong' }); break;
			case 'restart': restart(data.reason); break;
			case 'req': void this.request(data); break;
			case 'sub': channel(data.topic).join(this); break;
			case 'unsub': channels.get(data.topic)?.leave(this); break;
		}
	};
}

export function connect(port: Host) {
	const peer = new Peer(port);
	peers.add(peer);
	port.onmessage = peer.receive;
	if ('start' in port) port.start();
}
