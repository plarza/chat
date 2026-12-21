// The browser transport owns workers and ports. Connection owns user requests
// and feeds, which remain subscribed across a leader change.
import engineUrl from '../worker/index.ts?worker&url';
import type { Api, ApiMethod, FromBroker, FromEngine, FromWorker, ToBroker, ToEngine, TopicData, TopicKey } from '#lib/protocol.ts';
import { Connection } from './connection.ts';

export const tabId = crypto.randomUUID();
const link = new Connection();
type Method<M extends ApiMethod> = (...args: Parameters<Api[M]>) => Promise<Awaited<ReturnType<Api[M]>>>;
export const sdk = new Proxy({} as { [M in ApiMethod]: Method<M> }, {
	get: (_, method: ApiMethod) => (arg?: unknown) => link.call(method, arg)
});
export function subscribe<K extends TopicKey>(topic: K, listener: (value: TopicData<K>) => void) {
	return link.watch(topic, listener);
}

class Transport {
	private channel?: MessagePort;
	private owner?: Worker;
	private broker?: MessagePort;
	private failures: number[] = [];
	private timer?: ReturnType<typeof setTimeout>;
	private heard = 0;
	private confirmed = false;
	private closing = false;
	private lock = 'chat-engine:' + engineUrl;

	private request(msg: ToBroker) { this.broker?.postMessage(msg); }

	private receive = ({ data }: MessageEvent<FromWorker>) => {
		this.heard = Date.now();
		this.confirmed = true;
		switch (data.t) {
			case 'res': case 'ev': link.receive(data); break;
			case 'log': console[data.level]('[worker]', data.message); break;
			case 'reload':
				if (document.hidden) location.reload();
				else document.addEventListener('visibilitychange', () => location.reload(), { once: true });
				break;
		}
	};

	private detach() {
		clearTimeout(this.timer);
		const old = this.channel;
		if (!old) return;
		this.channel = undefined;
		old.onmessage = null;
		old.postMessage({ t: 'bye' });
		old.close();
	}

	private attach(port: MessagePort) {
		this.detach();
		this.channel = port;
		this.confirmed = false;
		this.heard = Date.now();
		port.onmessage = (event) => { if (port === this.channel) this.receive(event); };
		port.postMessage({ t: 'hello', tabId });
		link.attach((msg, buffers) => port.postMessage(msg, buffers ?? []));
		port.postMessage({ t: 'ping' });
		this.schedule();
	}

	private launch() {
		if (this.closing) return;
		this.owner?.terminate();
		const worker = new Worker(engineUrl, { type: 'module', name: 'chat-engine' });
		this.owner = worker;
		worker.onmessage = ({ data }: MessageEvent<FromEngine>) => {
			if (worker === this.owner && data.t === 'fatal') this.restart(data.reason);
		};
		worker.onerror = (event) => {
			if (worker === this.owner) this.restart(event.message);
		};
		if (this.broker) this.request({ t: 'leader', tabId });
		else {
			const { port1, port2 } = new MessageChannel();
			worker.postMessage({ t: 'connect' } satisfies ToEngine, [port2]);
			this.attach(port1);
		}
	}

	private restart(reason: string) {
		if (!this.owner) return this.request({ t: 'respawn', reason });
		const now = Date.now();
		this.failures = this.failures.filter((at) => now - at < 600_000);
		if (this.failures.length >= 5) {
			console.error('[bridge] repeated worker failure', reason);
			this.receive(new MessageEvent('message', { data: { t: 'ev', topic: 'session', data: {
				status: 'error', sync: 'terminated', syncing: false, error: 'Chat could not start. Reload to retry.'
			} } }));
			return;
		}
		this.failures.push(now);
		this.launch();
	}

	private schedule() {
		clearTimeout(this.timer);
		if (this.closing || document.hidden || !this.channel) return;
		this.timer = setTimeout(() => {
			if (document.hidden || !this.channel) return;
			const now = Date.now();
			const stalled = link.stalled(now);
			if (now - this.heard > (this.confirmed ? 30_000 : 120_000)) {
				this.heard = now;
				this.restart('No response from worker');
			} else if (stalled) {
				link.resume(now);
				this.channel.postMessage({ t: 'restart', reason: stalled });
			} else this.channel.postMessage({ t: 'ping' });
			this.schedule();
		}, 15_000);
	}

	private resume = () => {
		if (!document.hidden && this.channel) {
			this.heard = Date.now();
			link.resume(this.heard);
			this.channel.postMessage({ t: 'ping' });
		}
		this.schedule();
	};

	// Some browsers expose SharedWorker even when constructing one or
	// loading a module worker is blocked. Wait for its script before
	// entering the leadership queue so fallback cannot start two engines.
	private async openBroker() {
		if (typeof SharedWorker === 'undefined') return;
		let worker: SharedWorker;
		try {
			worker = new SharedWorker(new URL('../worker/broker.ts', import.meta.url), { type: 'module', name: 'chat-broker:' + engineUrl });
		} catch { return; }
		const port = worker.port;
		const ready = await new Promise<boolean>((resolve) => {
			const done = (ok: boolean) => {
				clearTimeout(timer);
				worker.removeEventListener('error', failed);
				port.onmessage = null;
				resolve(ok);
			};
			const failed = () => done(false);
			const timer = setTimeout(failed, 16_384);
			worker.addEventListener('error', failed);
			port.onmessage = (event: MessageEvent<FromBroker>) => done(event.data.t === 'ready');
		});
		if (ready) return port;
		port.close();
		return undefined;
	}

	async join(): Promise<boolean> {
		if (import.meta.env.VITE_DEMO === '1') {
			const demo = (await import('#lib/demo/demo.ts')).createDemoPort(this.receive);
			link.attach((message) => demo.postMessage(message));
			return true;
		}
		const lifetime = new Promise<void>(() => {});
		// Both worker types use this lock to detect a closed tab.
		await new Promise<void>((resolve, reject) => {
			void navigator.locks.request('tab:' + tabId, () => { resolve(); return lifetime; }).catch(reject);
		});
		document.addEventListener('visibilitychange', this.resume);
		window.addEventListener('pageshow', this.resume);
		window.addEventListener('pagehide', (event) => {
			if (event.persisted) return;
			this.closing = true;
			this.detach();
			this.broker?.close();
		});
		const port = await this.openBroker();
		if (this.closing) { port?.close(); return false; }
		if (!port) {
			return new Promise<boolean>((resolve, reject) => {
				void navigator.locks.request(this.lock, { ifAvailable: true }, (lock) => {
					if (!lock) { resolve(false); return; }
					this.launch();
					resolve(true);
					return lifetime;
				}).catch(reject);
			});
		}
		this.broker = port;
		port.onmessage = ({ data, ports }: MessageEvent<FromBroker>) => {
			if (this.closing) return;
			switch (data.t) {
				case 'port': this.attach(ports[0]); break;
				case 'connect': this.owner?.postMessage({ t: 'connect' } satisfies ToEngine, [ports[0]]); break;
				case 'respawn': if (this.owner) this.restart(data.reason); break;
			}
		};
		this.request({ t: 'join', tabId });
		return new Promise<boolean>((resolve, reject) => {
			void navigator.locks.request(this.lock, () => {
				this.launch();
				resolve(true);
				return lifetime;
			}).catch(reject);
			// A follower joins through its port while its lock request waits.
			port.addEventListener('message', () => resolve(true), { once: true });
		});
	}
}

let joining: Promise<boolean> | undefined;
export function connect() { return joining ??= new Transport().join(); }
