// A channel can be replaced when the tab that owns OPFS closes. Only
// operations with a stable transaction ID can safely cross that boundary.
import { applyTimeline, type ApiMethod, type FromWorker, type SessionState, type TimelineEvent, type TimelineState, type ToWorker } from '#lib/protocol.ts';

type Send = (msg: ToWorker, transfers?: Transferable[]) => void;
type Event = Extract<FromWorker, { t: 'ev' | 'res' }>;
type Listener = (value: any) => void;
type Request = {
	id: number; method: ApiMethod; arg: unknown; buffers: ArrayBuffer[];
	resolve: Listener; reject: (e: Error) => void; dispatched?: number; retryable?: boolean;
};
type Feed = { listeners: Set<Listener>; active: boolean; repairing: boolean; latest?: unknown };

const publicCalls = new Set<ApiMethod>(['discover', 'startOAuth', 'finishOAuth', 'abortOAuth', 'loginPassword', 'logout', 'tabFocus']);
const globalFeeds = new Set(['session', 'rooms', 'spaces', 'crypto', 'verification', 'notify']);

// Snapshot reactive arguments at intent time. Include nested thumbnails, but
// never transfer a backing allocation shared by an arbitrary typed-array view.
function capture(value: any, transfers: Set<ArrayBuffer>): any {
	if (value instanceof ArrayBuffer) { transfers.add(value); return value; }
	if (!value || typeof value !== 'object' || ArrayBuffer.isView(value) || value instanceof Blob) return value;
	if (Array.isArray(value)) return value.map((entry) => capture(entry, transfers));
	const plain: Record<string, unknown> = Object.create(null);
	for (const key of Object.keys(value)) plain[key] = capture(value[key], transfers);
	return plain;
}

export class Connection {
	private feeds = new Map<string, Feed>();
	private calls = new Map<number, Request>();
	private next = 1;
	private send?: Send;
	private status: SessionState['status'] = 'booting';
	private account?: SessionState;
	restoringSince = 0;

	attach(send: Send) {
		this.send = send;
		this.status = 'booting';
		this.restoringSince = Date.now();
		for (const call of this.calls.values()) {
			if (call.retryable) call.dispatched = undefined;
			else if (call.dispatched !== undefined) this.fail(call, 'The connection to the client restarted');
		}
		for (const feed of this.feeds.values()) {
			feed.active = false;
			feed.latest = undefined;
			feed.repairing = false;
		}
		this.flush();
	}

	private fail(request: Request, reason: string) {
		this.calls.delete(request.id);
		request.reject(new Error(reason));
	}

	private activate(topic: string, feed: Feed) {
		if (feed.active || !this.send || (this.status !== 'ready' && !globalFeeds.has(topic))) return;
		feed.active = true;
		this.send({ t: 'sub', topic });
	}

	private dispatch(request: Request) {
		if (!this.send || request.dispatched !== undefined) return;
		const { id, method, arg, buffers } = request;
		if (!publicCalls.has(method) && this.status !== 'ready') {
			if (this.status === 'signedOut' || this.status === 'error') this.fail(request, 'Sign in to continue');
			return;
		}
		// Both the engine queue and Matrix deduplicate keyed sends on the
		// same device. A transferred attachment cannot be replayed here.
		const account = this.account;
		request.retryable = (method === 'send' || method === 'sendSticker') && !buffers.length
			&& !!account?.userId && !!account.deviceId && !!account.homeserver
			&& !!(arg as { transactionId?: string })?.transactionId;
		request.dispatched = Date.now();
		try {
			this.send({ t: 'req', id, method, arg }, buffers);
			// The worker now owns the input. Never pin a large upload until the reply.
			if (!request.retryable) request.arg = undefined;
			request.buffers = [];
		} catch (error) {
			this.calls.delete(id);
			request.reject(error instanceof Error ? error : new Error(String(error)));
		}
	}

	private flush() {
		for (const [key, feed] of this.feeds) this.activate(key, feed);
		for (const call of this.calls.values()) this.dispatch(call);
	}

	private session(next: SessionState) {
		const previous = this.account;
		const changed = previous && next.status === 'ready' && (previous.userId !== next.userId
			|| previous.deviceId !== next.deviceId || previous.homeserver !== next.homeserver);
		if (changed || next.status === 'signedOut' || next.status === 'error') {
			for (const [key, feed] of this.feeds) {
				if (globalFeeds.has(key)) continue;
				if (feed.active) this.send?.({ t: 'unsub', topic: key });
				feed.active = false;
				feed.latest = undefined;
				feed.repairing = false;
			}
			for (const call of this.calls.values()) if (!publicCalls.has(call.method)) this.fail(call, 'Sign in to continue');
			this.account = undefined;
		}
		if (next.status === 'ready') this.account = next;
		if (next.status === 'booting' || next.status === 'restoring') this.restoringSince ||= Date.now();
		else this.restoringSince = 0;
		this.status = next.status;
		this.flush();
	}

	receive(message: Event) {
		if (message.t === 'res') {
			const call = this.calls.get(message.id);
			if (!call) return;
			this.calls.delete(message.id);
			if (message.ok) call.resolve(message.value);
			else call.reject(new Error(message.error));
			return;
		}
		const { topic } = message;
		if (topic === 'session') this.session(message.data as SessionState);
		const feed = this.feeds.get(topic);
		if (!feed?.active) return;
		let value = message.data;
		if (topic.startsWith('timeline:')) {
			const next = applyTimeline(feed.latest as TimelineState | undefined, value as TimelineEvent);
			if (next === 'stale') {
				if (!feed.repairing) {
					feed.repairing = true;
					void this.call('timelineSnapshot', { topic }).catch((e) => console.warn('[timeline] refresh failed', e))
						.finally(() => { feed.repairing = false; });
				}
				return;
			}
			if (next === feed.latest) return;
			value = next;
		}
		feed.latest = value;
		for (const fn of feed.listeners) fn(value);
	}

	call<T>(method: ApiMethod, input: unknown): Promise<T> {
		return new Promise<T>((resolve, reject) => {
			const transfers = new Set<ArrayBuffer>();
			const arg = capture(input, transfers);
			const request = { id: this.next++, method, arg, buffers: [...transfers], resolve, reject };
			this.calls.set(request.id, request);
			this.dispatch(request);
		});
	}

	watch(key: string, callback: Listener): () => void {
		let feed = this.feeds.get(key);
		if (!feed) this.feeds.set(key, feed = { active: false, repairing: false, listeners: new Set() });
		const current = feed;
		const listen = (data: unknown) => callback(data);
		const last = feed.latest;
		feed.listeners.add(listen);
		this.activate(key, feed);
		if (last !== undefined) queueMicrotask(() => {
			if (current.listeners.has(listen) && current.latest === last) listen(last);
		});
		return () => {
			if (!current.listeners.delete(listen) || current.listeners.size) return;
			this.feeds.delete(key);
			if (current.active) this.send?.({ t: 'unsub', topic: key });
		};
	}

	resume(now: number) {
		if (this.restoringSince) this.restoringSince = now;
		for (const call of this.calls.values()) if (call.dispatched !== undefined) call.dispatched = now;
	}

	stalled(now: number) {
		if (this.restoringSince && now - this.restoringSince > 120_000) return 'Session restore timed out';
		for (const { method, dispatched } of this.calls.values()) {
			if (dispatched === undefined) continue;
			const limit = method === 'members' ? 300_000 : method === 'paginate' ? 120_000 : Infinity;
			if (now - dispatched > limit) return method + ' timed out';
		}
		return undefined;
	}
}
