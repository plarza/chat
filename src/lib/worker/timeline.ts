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
import { marked } from 'marked';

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

// ---------------------------------------------------------------------------------------------
// What a message says: Markdown to Matrix content.
// ---------------------------------------------------------------------------------------------

const escapeHtml = (s: string) => s.replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' })[c]!);
const escapeAttr = escapeHtml;

/** Markdown to HTML; none when the Markdown says nothing plain text doesn't. */
function markdown(body: string): string | undefined {
	const html = (marked.parse(body, { async: false, gfm: true, breaks: true }) as string).trim();
	const single = html.match(/^<p>([\s\S]*)<\/p>$/);
	const inner = single && !single[1].includes('<p>') ? single[1] : html;
	return inner === escapeHtml(body).replace(/\n/g, '<br>') ? undefined : inner;
}

/** Markdown to HTML with custom emoji as inline images. */
function withEmotes(body: string, emotes: Record<string, string>): string | undefined {
	// Characters of no use in a message stand in for the emoji, so Markdown leaves their names alone.
	const used: string[] = [];
	const md = body.replace(/:([a-z0-9_-]+):/gi, (all, code: string) => (emotes[code] ? String.fromCodePoint(0xf0000 + used.push(code) - 1) : all));
	if (!used.length) return undefined;
	const each = (s: string, f: (code: string) => string) => s.replace(/[\u{f0000}-\u{ffffd}]/gu, (c) => (used[c.codePointAt(0)! - 0xf0000] ? f(used[c.codePointAt(0)! - 0xf0000]) : c));
	// In code and inside tags (a link's address) they're what was typed.
	const typed = (marked.parse(md, { async: false, gfm: true, breaks: true }) as string).replace(/<code[^>]*>[\s\S]*?<\/code>|<[^>]*>/g, (m) => each(m.replace(/%F3%B[0-9A-F](?:%[89AB][0-9A-F]){2}/g, decodeURIComponent), (c) => `:${c}:`));
	const html = each(typed, (c) => `<img data-mx-emoticon src="${escapeAttr(emotes[c])}" alt=":${escapeAttr(c)}:" title=":${escapeAttr(c)}:" height="32" />`).trim();
	// A single paragraph goes without its <p>.
	const single = html.match(/^<p>([\s\S]*)<\/p>$/);
	return single && !single[1].includes('<p>') ? single[1] : html;
}

function htmlOf(body: string, plain = false, emotes?: Record<string, string>) {
	if (plain) return undefined;
	return (emotes && withEmotes(body, emotes)) || markdown(body);
}

function content(body: string, kind: OutgoingMessage['kind'] = 'text', mentions?: OutgoingMessage['mentions'], plain = false, emotes?: Record<string, string>) {
	const c: Record<string, unknown> = { msgtype: kind === 'emote' ? 'm.emote' : kind === 'notice' ? 'm.notice' : 'm.text', body };
	const html = htmlOf(body, plain, emotes);
	if (html) {
		c.format = 'org.matrix.custom.html';
		c.formatted_body = html;
	}
	c['m.mentions'] = mentions ? { user_ids: mentions.userIds, ...(mentions.room && { room: true }) } : {};
	return c;
}

handle('send', (m: OutgoingMessage) =>
	call('send', { roomId: m.roomId, threadRoot: m.threadRoot, replyTo: m.replyTo, content: content(m.body, m.kind, m.mentions, m.plain, m.emotes) })
);

handle('edit', (a: { roomId: string; threadRoot?: string; itemId: string; body: string; caption?: boolean; mentions?: OutgoingMessage['mentions']; emotes?: Record<string, string> }) =>
	a.caption
		? call('edit', {
				roomId: a.roomId,
				itemId: a.itemId,
				caption: true,
				body: a.body,
				html: htmlOf(a.body, false, a.emotes),
				mentions: a.mentions ? { user_ids: a.mentions.userIds, ...(a.mentions.room && { room: true }) } : undefined
			})
		: call('edit', { roomId: a.roomId, itemId: a.itemId, content: content(a.body, 'text', a.mentions, false, a.emotes) })
);

handle('sendSticker', (a: unknown) => call('sendSticker', a));

handle('sendAttachment', async (a: OutgoingAttachment) => {
	const { data, thumbnail, caption, ...rest } = a;
	const args = {
		...rest,
		thumbnail: thumbnail && { mimetype: thumbnail.mimetype, width: thumbnail.width, height: thumbnail.height },
		captionContent: caption ? content(caption, 'text', a.mentions, false, a.emotes) : undefined
	};
	try {
		await requireClient().sendAttachment(JSON.stringify(args), new Uint8Array(data), thumbnail ? new Uint8Array(thumbnail.data) : undefined);
		// Queued: its progress shows on its local echo in the timeline from here.
		emit(`upload:${a.localId}`, { current: 1, total: 1, done: true }, { snapshot: false });
	} catch (e) {
		emit(`upload:${a.localId}`, { current: 0, total: 1, error: String(e) }, { snapshot: false });
		throw e;
	}
});
