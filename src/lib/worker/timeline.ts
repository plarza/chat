// Timelines: one per open room (live, threaded replies hidden) and per open thread, plus the
// room's pinned messages (`pinned`) and a window of history around one event (`at:<eventId>`).
// The second part of a key picks which: a thread root, `pinned` or `at:<eventId>`.
//
// A timeline is opened by its first subscriber and closed by its last, across tabs. The engine
// sends a snapshot, then ops on it; the worker keeps the list as it stands for late subscribers.

import type { OutgoingAttachment, OutgoingMessage, TItem, TimelineEvent } from '#lib/protocol.ts';
import { applyOps } from '#lib/protocol.ts';
import { emit, emitDelta, handle, setSnapshot, topicStarter } from './hub';
import { call, requireClient, route } from './session';

interface Open {
	items: TItem[];
	pagination: TimelineEvent extends infer E ? (E extends { kind: 'snapshot'; pagination: infer P } ? P : never) : never;
}
const open = new Map<string, Open>();

route('timeline', (topic, _kind, e: TimelineEvent) => {
	let o = open.get(topic);
	if (e.kind === 'snapshot') {
		o = { items: e.items, pagination: e.pagination };
		open.set(topic, o);
		emit(topic, e);
		return;
	}
	if (!o) return;
	if (e.kind === 'diff') applyOps(o.items, e.ops);
	else o.pagination = e.state;
	emitDelta(topic, e);
	setSnapshot(topic, { kind: 'snapshot', items: o.items, pagination: o.pagination } satisfies TimelineEvent);
});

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
