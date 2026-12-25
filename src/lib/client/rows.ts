// The engine's lists, read from its rows (sdk/src/rows.rs says how they're made). One place knows
// the columns: this one here, ios/Shared/Rows.swift on the phone.

import { decode, Rows, type Change, type Row } from '#store/rows';
import type {
	Member,
	Membership,
	MessageHit,
	MessagePreview,
	NotificationMode,
	PageContent,
	PageInfo,
	PaginationState,
	RoomSummary,
	SendState,
	Space,
	SpaceChild,
	TContent,
	TEmbedded,
	TEvent,
	TItem
} from '#lib/protocol.ts';

const some = (r: Row, c: number) => (r.isNull(c) ? undefined : r.text(c));
const number = (r: Row, c: number) => (r.isNull(c) ? undefined : r.number(c));
const names = (r: Row, c: number) => (r.isNull(c) ? [] : r.text(c).split('\n'));

/** A list inside a row. */
function list<T>(r: Row, c: number, make: (row: Row) => T): T[] {
	if (r.isNull(c)) return [];
	const b = r.bytes(c);
	return Array.from(new Rows(b.buffer as ArrayBuffer, b.byteOffset, b.byteLength), make);
}

const emotes = (r: Row, c: number) => (r.isNull(c) ? undefined : Object.fromEntries(list(r, c, (e) => [e.text(0), e.text(1)])));

// ---------------------------------------------------------------------------------------------
// A timeline
// ---------------------------------------------------------------------------------------------

const SAY = ['text', 'notice', 'emote'] as const;
const FILE = ['image', 'video', 'audio', 'voice', 'file', 'sticker'] as const;
const QUOTE = ['ready', 'pending', 'unavailable'] as const;

const quote = (r: Row): TEmbedded => ({
	eventId: r.text(0),
	state: QUOTE[r.number(1)],
	senderId: some(r, 2),
	senderName: some(r, 3),
	preview: r.text(4),
	thumb: some(r, 5)
});

function content(r: Row, flags: number): TContent {
	const kind = r.number(9);
	const text = r.text(10);
	const html = some(r, 11);
	if (kind < 3) return { type: 'text', kind: SAY[kind], body: text, html, mentions: r.isNull(21) ? undefined : names(r, 21) };
	if (kind < 9)
		return {
			type: 'media',
			kind: FILE[kind - 3],
			filename: r.text(12),
			caption: text || undefined,
			captionHtml: html,
			media: {
				source: r.text(13),
				thumbnail: some(r, 14),
				mimetype: some(r, 15),
				size: number(r, 16),
				width: number(r, 17),
				height: number(r, 18),
				blurhash: some(r, 19),
				durationMs: number(r, 20),
				animated: !!(flags & 256)
			},
			waveform: r.isNull(21) ? undefined : r.text(21).split(' ').map(Number)
		};
	switch (kind) {
		case 9:
			return { type: 'location', body: text, geoUri: html ?? '' };
		case 10:
			return {
				type: 'poll',
				question: text,
				answers: list(r, 21, (a) => ({ id: a.text(0), text: a.text(1), votes: a.number(2), mine: a.number(3) === 1 })),
				ended: !!(flags & 512),
				maxSelections: r.number(22)
			};
		case 11:
			return { type: 'redacted', reason: text || undefined };
		case 12:
			return { type: 'utd', cause: text };
		case 13:
			return { type: 'notice', text, userId: html, update: !!(flags & 128) };
		case 14:
			return { type: 'call', text, active: !!(flags & 1024) };
		default:
			return { type: 'unsupported', eventType: text };
	}
}

function sending(r: Row): SendState | undefined {
	if (r.isNull(29)) return;
	const state = r.number(29);
	if (state === 0) return { state: 'sending', progress: r.isNull(32) ? undefined : { current: r.number(31), total: r.number(32) } };
	return state === 3 ? { state: 'sent' } : { state: 'failed', error: r.text(30), recoverable: state === 2 };
}

export function item(r: Row): TItem {
	const id = r.text(0);
	const ts = r.number(2);
	switch (r.number(1)) {
		case 1:
			return { kind: 'day', id, ts };
		case 2:
			return { kind: 'readMarker', id };
		case 3:
			return { kind: 'start', id };
	}
	const flags = r.number(3);
	const event: TEvent = {
		kind: 'event',
		id,
		eventId: some(r, 4),
		txnId: some(r, 5),
		senderId: r.text(6),
		senderName: some(r, 7),
		senderAvatar: some(r, 8),
		nameAmbiguous: !!(flags & 64),
		isOwn: !!(flags & 1),
		ts,
		content: content(r, flags),
		edited: !!(flags & 2),
		editable: !!(flags & 4),
		canReply: !!(flags & 8),
		reactions: list(r, 23, (x) => {
			const senders = names(x, 2);
			return { key: x.text(0), count: senders.length, senders, mine: x.number(1) === 1 };
		}),
		readBy: list(r, 24, (x) => ({ userId: x.text(0), ts: x.number(1) })),
		send: sending(r),
		replyTo: list(r, 25, quote)[0],
		threadRoot: some(r, 26),
		thread: r.isNull(27) ? undefined : { count: r.number(27), latest: list(r, 28, quote)[0] },
		shield: r.isNull(33) ? undefined : { level: flags & 2048 ? 'red' : 'grey', reason: r.text(33) },
		jumbo: !!(flags & 16),
		isLocal: !!(flags & 32)
	};
	return event;
}

const PAGINATION: PaginationState[] = ['idle', 'loading', 'start'];
/** `live`: the first of a chat's pages that's live, 0 when all of it is. `whole`: all its history is on this device. */
export const timelineState = (r: Row) => ({ pagination: PAGINATION[r.number(0)], fullyRead: some(r, 1) ?? null, live: r.number(2), whole: r.number(3) === 1 });

// ---------------------------------------------------------------------------------------------
// The chat list and spaces
// ---------------------------------------------------------------------------------------------

const MEMBERSHIP: Membership[] = ['joined', 'invited', 'left', 'knocked', 'banned'];

const preview = (r: Row): MessagePreview => {
	const flags = r.number(4);
	return {
		senderId: r.text(0),
		senderName: some(r, 1),
		text: r.text(2),
		ts: r.number(3),
		isOwn: !!(flags & 1),
		sending: !!(flags & 2),
		isEvent: !!(flags & 4),
		update: !!(flags & 8),
		failed: !!(flags & 16),
		thumb: some(r, 5),
		emotes: emotes(r, 6)
	};
};

export function room(r: Row): RoomSummary {
	const is = (bit: number) => !!(r.number(5) & (1 << bit));
	return {
		id: r.text(0),
		name: r.text(1),
		avatarUrl: some(r, 2),
		topic: some(r, 3),
		alias: some(r, 4),
		isDm: is(0),
		isSpace: is(1),
		isEncrypted: is(2),
		isPublic: is(3),
		isFavourite: is(4),
		isLowPriority: is(5),
		empty: is(6),
		membership: MEMBERSHIP[r.number(6)],
		inviterId: some(r, 7),
		inviterName: some(r, 8),
		heroes: list(r, 9, (h) => ({ userId: h.text(0), displayName: some(h, 1), avatarUrl: some(h, 2) })),
		memberCount: r.number(10),
		unread: { messages: r.number(11), notifications: r.number(12), mentions: r.number(13), marked: is(7) },
		notificationMode: some(r, 14) as NotificationMode | undefined,
		successor: some(r, 15),
		pinned: names(r, 16),
		call: { active: is(8), participants: names(r, 17) },
		latest: list(r, 18, preview)[0],
		lastMessage: list(r, 19, preview)[0],
		typing: names(r, 20)
	};
}

export const space = (r: Row): Space => ({
	id: r.text(0),
	name: r.text(1),
	avatarUrl: some(r, 2),
	topic: some(r, 3),
	level: r.number(4),
	memberCount: r.number(5),
	descendants: names(r, 6)
});

// ---------------------------------------------------------------------------------------------
// Lists asked for once
// ---------------------------------------------------------------------------------------------

const person = (r: Row) => ({ userId: r.text(0), displayName: some(r, 1), avatarUrl: some(r, 2) });

const child = (r: Row): SpaceChild => ({
	id: r.text(0),
	name: r.text(1),
	avatarUrl: some(r, 2),
	topic: some(r, 3),
	isSpace: r.number(4) === 1,
	memberCount: r.number(5),
	joined: r.number(6) === 1,
	via: names(r, 7)
});

const member = (r: Row): Member => ({
	userId: r.text(0),
	displayName: some(r, 1),
	avatarUrl: some(r, 2),
	membership: r.text(3) as Member['membership'],
	powerLevel: r.number(4),
	role: r.text(5) as Member['role'],
	ambiguous: r.number(6) === 1
});

const hit = (r: Row): MessageHit => ({
	eventId: r.text(0),
	roomId: r.text(1),
	senderId: r.text(2),
	senderName: some(r, 3),
	senderAvatar: some(r, 4),
	ts: r.number(5),
	text: r.text(6),
	emotes: emotes(r, 7),
	cursor: some(r, 8)
});

const past = (r: Row) => ({ id: r.text(0), name: r.text(1), avatarUrl: some(r, 2), isSpace: r.number(3) === 1, banned: r.number(4) === 1 });

const all = <T>(changes: Change[], make: (row: Row) => T) => Array.from(changes[0].rows, make);

/** What the engine answers to `list(method)`, by method. */
/** Copied out: the buffer it came in goes with its rows. */
const shorts = (b: Uint8Array) => new Uint16Array(b.slice().buffer);

const pageInfo = (r: Row): PageInfo => ({
	id: r.number(0),
	coming: r.number(1) === 2,
	rows: number(r, 2),
	time: number(r, 3),
	shape: r.isNull(4) ? undefined : shorts(r.bytes(4)),
	height: number(r, 5),
	look: some(r, 6)
});

function pageContents(changes: Change[]): PageContent[] {
	const about = changes.find((c) => c.view === 100)?.rows;
	if (!about) return [];
	return Array.from(about, (a, i) => {
		const items = Array.from(changes[i].rows, item);
		const after = a.number(2) ? items.pop() : undefined, before = a.number(1) ? items.shift() : undefined;
		return { id: a.number(0), items, before, after };
	});
}

export const LISTS = {
	pageTable: (c: Change[]) => Array.from(c[0]?.rows ?? [], pageInfo),
	pages: pageContents,
	roomPreview: (c: Change[]) => all(c, item),
	members: (c: Change[]) => all(c, member),
	spaceChildren: (c: Change[]) => all(c, child),
	leftRooms: (c: Change[]) => all(c, past),
	searchUsers: (c: Change[]) => all(c, person),
	searchPage: (c: Change[]) => {
		const about = c[1].rows.row(0);
		return { hits: all(c, hit), more: about.number(0) === 1, pending: about.number(1) === 1 };
	}
};

export type ListMethod = keyof typeof LISTS;
export const isList = (method: string): method is ListMethod => method in LISTS;
export const readList = <M extends ListMethod>(method: M, bytes: Uint8Array) => LISTS[method](decode(bytes).changes) as ReturnType<(typeof LISTS)[M]>;
