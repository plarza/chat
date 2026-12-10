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
import { emit, emitDelta, handle, setSnapshot, topicStarter } from './hub';
import { call, requireClient, route } from './session';

const open = new Map<string, TimelineState>();

/** Asks the engine for a topic's whole list: it comes as a snapshot, to every subscriber. */
function resync(topic: string) {
	call('timelineSnapshot', { topic }).catch((e) => console.warn(`[timeline] ${topic}: no snapshot`, e));
}

route('timeline', (topic, _kind, e: TimelineEvent) => {
	const next = applyTimeline(open.get(topic), e);
	if (next === 'stale') return resync(topic);
	open.set(topic, next);
	if (e.kind === 'snapshot') emit(topic, e);
	else {
		emitDelta(topic, e);
		setSnapshot(topic, next);
	}
});

handle('timelineSnapshot', (a: { topic: string }) => call('timelineSnapshot', a));

topicStarter(
	'timeline',
	async (topic) => {
		const client = requireClient();
		await client.subscribe(topic);
		return () => {
			open.delete(topic);
			try {
				client.unsubscribe(topic);
			} catch {}
		};
	},
	// A room you just left stays open a minute: a quick look elsewhere and back is instant.
	{ ms: 60_000, max: 4, only: (rest) => !rest.includes('|') }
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
