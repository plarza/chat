import { SvelteMap } from 'svelte/reactivity';
import type { OutgoingMessage, PaginationState, SessionState, TEvent, TimelineState, TItem } from '#lib/protocol.ts';
import { sdk, subscribe } from './bridge.ts';
import { onForget, previewOf, rememberedTimeline, rememberTimeline } from './cache.ts';

function address(room: string, thread?: string): `timeline:${string}` {
	return thread ? `timeline:${room}|${thread}` : `timeline:${room}`;
}

// A single speculative read is enough for pointer intent. A click during it
// joins the same topic, and the first live view takes over its subscription.
let intent: { room: string; stop: () => void; expires: ReturnType<typeof setTimeout> } | undefined;
function release() {
	if (!intent) return;
	clearTimeout(intent.expires);
	intent.stop();
	intent = undefined;
}
export function prepareRoom(room: string) {
	if (intent?.room === room) return;
	release();
	const stop = subscribe(address(room), () => {});
	intent = { room, stop, expires: setTimeout(release, 1500) };
}

const pending = new SvelteMap<string, TEvent[]>();
onForget.add(() => { release(); pending.clear(); });

export async function sendText(message: OutgoingMessage, author: SessionState) {
	if (!author.userId || import.meta.env.VITE_DEMO === '1') return sdk.send(message);
	const key = address(message.roomId, message.threadRoot);
	const txn = globalThis.crypto.randomUUID();
	const echo: TEvent = {
		kind: 'event', id: 'txn:' + txn, txnId: txn, ts: Date.now(), senderId: author.userId,
		senderName: author.displayName, senderAvatar: author.avatarUrl, isOwn: true, isLocal: true,
		content: { type: 'text', kind: message.kind ?? 'text', body: message.body },
		reactions: [], readBy: [], editable: false, edited: false, canReply: false,
		send: { state: 'sending' }, threadRoot: message.threadRoot
	};
	pending.set(key, [...pending.get(key) ?? [], echo]);
	try {
		await sdk.send({ ...message, transactionId: txn });
	} finally {
		// Successful enqueues emit their authoritative echo before resolving.
		// On rejection the composer restores the original draft and attachments.
		const remaining = pending.get(key)?.filter((row) => row !== echo);
		if (remaining?.length) pending.set(key, remaining);
		else pending.delete(key);
	}
}

export class TimelineView {
	readonly roomId: string;
	readonly threadRoot?: string;
	private readonly key: `timeline:${string}`;
	private readonly stop: () => void;
	private base = $state.raw<TItem[]>([]);
	private closed = false;
	private retry?: ReturnType<typeof setTimeout>;
	private back = false;
	private attempts = 0;
	private forwardAttempts = 0;
	private forwardRetry?: ReturnType<typeof setTimeout>;
	ready = $state(false);
	fullyRead = $state<string>();
	pagination = $state<PaginationState>('idle');
	forward = $state<'idle' | 'loading' | 'end'>('end');
	items = $derived.by(() => {
		const additions = pending.get(this.key);
		if (!additions?.length) return this.base;
		const missing = additions.filter((echo) => !this.base.some((item) => item.id === echo.id));
		return missing.length ? this.base.concat(missing) : this.base;
	});

	constructor(roomId: string, threadRoot?: string) {
		this.roomId = roomId;
		this.threadRoot = threadRoot;
		this.key = address(roomId, threadRoot);
		if (threadRoot?.startsWith('at:')) this.forward = 'idle';
		if (!threadRoot) {
			const cached = previewOf(roomId);
			if (cached) this.base = cached;
			else void rememberedTimeline(roomId).then((items) => {
				if (items && !this.closed && !this.ready) this.base = items;
			});
		}
		this.stop = subscribe(this.key, (state) => this.accept(state));
		if (!threadRoot && intent?.room === roomId) release();
	}

	private accept(state: TimelineState) {
		if (this.closed) return;
		if (!this.ready) this.fullyRead = state.fullyRead ?? undefined;
		this.ready = true;
		this.pagination = state.pagination;
		if (this.base === state.items) return;
		const prior = this.base;
		this.base = state.items;
		if (!this.threadRoot) rememberTimeline(this.roomId, state.items, prior);
	}

	async paginate(count = 40) {
		if (this.closed || !this.ready || this.back || this.retry || this.pagination !== 'idle') return;
		this.back = true;
		this.pagination = 'loading';
		try {
			const start = await sdk.paginate({ roomId: this.roomId, threadRoot: this.threadRoot, count });
			if (!this.closed) this.pagination = start ? 'start' : 'idle';
			this.attempts = 0;
		} catch {
			if (this.closed) return;
			this.pagination = 'idle';
			this.retry = setTimeout(() => {
				this.retry = undefined;
				void this.paginate(count);
			}, Math.min(30_000, 1000 * 2 ** this.attempts++));
		} finally { this.back = false; }
	}

	async paginateForward(count = 40) {
		if (this.closed || !this.ready || this.forward !== 'idle' || !this.threadRoot) return;
		this.forward = 'loading';
		try {
			const end = await sdk.paginateForward({ roomId: this.roomId, threadRoot: this.threadRoot, count });
			if (!this.closed) this.forward = end ? 'end' : 'idle';
			this.forwardAttempts = 0;
		} catch {
			if (this.closed) return;
			// Re-arm edge detection after the delay. A failure must neither
			// spin a request per frame nor strand a reader at a short page.
			this.forwardRetry = setTimeout(() => {
				if (!this.closed) this.forward = 'idle';
			}, Math.min(30_000, 1000 * 2 ** this.forwardAttempts++));
		}
	}

	async markAllRead() {
		if (this.closed || !this.ready) return;
		const row = this.base.findLast((item) => item.kind === 'event' && item.eventId);
		if (row?.kind !== 'event') return;
		const prior = this.fullyRead;
		this.fullyRead = row.eventId;
		try { await sdk.markRead({ roomId: this.roomId, fully: true }); }
		catch { if (!this.closed && this.fullyRead === row.eventId) this.fullyRead = prior; }
	}

	destroy() {
		if (this.closed) return;
		this.closed = true;
		clearTimeout(this.retry);
		clearTimeout(this.forwardRetry);
		this.stop();
	}
}
