import { SvelteMap } from 'svelte/reactivity';
import type { OutgoingMessage, SessionState, TEvent, TimelineState, TItem } from '#lib/protocol.ts';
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
	ready = $state(false);
	fullyRead = $state<string>();
	/** The first of the chat's pages that's live (`history`), 0 when all of it is; unknown until it's open. */
	live = $state<number>();
	/** All of its history is on this device. */
	whole = $state(true);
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
		this.live = state.live ?? 0;
		this.whole = state.whole ?? true;
		if (this.base === state.items) return;
		const prior = this.base;
		this.base = state.items;
		if (!this.threadRoot) rememberTimeline(this.roomId, state.items, prior);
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
		this.stop();
	}
}
