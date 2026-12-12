// Timelines: one per open room (live, threaded replies hidden) and per open thread, plus the
// room's pinned messages (`pinned`) and a window of history around one event (`at:<eventId>`).
// The second part of a key picks which: a thread root, `pinned` or `at:<eventId>`.
//
// A timeline is opened by its first subscriber and closed by its last, across tabs. The engine
// sends a snapshot, then diffs on it, each from one version of the list to the next; the worker
// keeps the list as it stands for late subscribers, and asks the engine for the whole of it again
// if a diff doesn't follow on from what it has (`TimelineEvent`).

import type { OutgoingAttachment, OutgoingMessage, TimelineEvent, TimelineState } from '#lib/protocol.ts';
import { applyTimeline } from '#lib/protocol.ts';
import { emit, emitDelta, handle, setSnapshot, snapshot, topicStarter } from './hub';
import { call, requireClient, route } from './session';

/** Asks the engine for a topic's whole list: it comes as a snapshot, to every subscriber. */
function resync(topic: string) {
	call('timelineSnapshot', { topic }).catch((e) => console.warn(`[timeline] ${topic}: no snapshot`, e));
}

route('timeline', (topic, _kind, e: TimelineEvent) => {
	const previous = snapshot(topic) as TimelineState | undefined;
	const next = applyTimeline(previous, e);
	if (next === 'stale') return resync(topic);
	if (next === previous) return;
	if (e.kind === 'snapshot') emit(topic, e);
	else {
		emitDelta(topic, e);
		setSnapshot(topic, next);
	}
});

handle('timelineSnapshot', (a: { topic: string }) => call('timelineSnapshot', a));

topicStarter(
	'timeline',
	async (topic, _key, signal) => {
		const client = requireClient();
		signal.addEventListener('abort', () => {
			try { client.unsubscribe(topic); } catch {}
		}, { once: true });
		try {
			await client.subscribe(topic);
		} catch (e) {
			if (signal.aborted) return;
			if (!topic.includes('|at:')) throw e;
			// A failed /context has no target. Resolve this jump as unavailable so the
			// room can keep its current timeline and the hub won't retry it forever.
			emit(topic, { kind: 'snapshot', v: 0, items: [], pagination: 'start' } satisfies TimelineState);
			return;
		}

	},
	// Keep one small live view for a quick return. A deep scroll can hold
	// thousands of rows in both Rust and JS. Release it on the last unsubscribe.
	{ ms: 5000, max: 1, only: (rest) => {
		const view = snapshot(`timeline:${rest}`) as TimelineState | undefined;
		return !rest.includes('|') && !!view && view.items.length <= 100;
	} }
);

// The engine makes the message's content: its Markdown, mentions and custom emoji.
handle('send', (m: OutgoingMessage) => call('send', m));

handle('edit', (a: { roomId: string; threadRoot?: string; itemId: string; body: string; caption?: boolean; mentions?: OutgoingMessage['mentions']; emotes?: Record<string, string> }) => call('edit', a));

handle('sendSticker', (a: unknown) => call('sendSticker', a));

handle('sendAttachment', async (a: OutgoingAttachment) => {
	const { data, thumbnail, ...rest } = a;
	const args = { ...rest, thumbnail: thumbnail && { mimetype: thumbnail.mimetype, width: thumbnail.width, height: thumbnail.height } };
	try {
		await requireClient().sendAttachment(JSON.stringify(args), new Uint8Array(data), thumbnail ? new Uint8Array(thumbnail.data) : undefined);
		// Queued: its progress shows on its local echo in the timeline from here.
		emit(`upload:${a.localId}`, { current: 1, total: 1, done: true }, { snapshot: false });
	} catch (e) {
		emit(`upload:${a.localId}`, { current: 0, total: 1, error: String(e) }, { snapshot: false });
		throw e;
	}
});
