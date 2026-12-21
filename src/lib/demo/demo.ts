// Demo mode: an in-tab stand-in for the SDK worker, speaking the same protocol with fixture data.
// For looking at the UI without an account: run or build with VITE_DEMO=1. Never in a normal
// build: the bridge only imports this module when the flag is set, so it and its photos stay out.

import type { FromWorker, Member, RoomSummary, Space, TContent, TEvent, TItem, ToWorker } from '#lib/protocol.ts';


import { DMS, INVITE, ME as ME_KEY, ONLINE as ONLINE_KEYS, PEOPLE, ROOMS, SERVER as HS, SPACES, type Line, type Who } from './data.ts';

const photos = import.meta.glob<string>('./img/*.png', { eager: true, query: '?url', import: 'default' });
const photo = (file: string) => photos[`./img/${file}`];

const ME = `@${ME_KEY}:${HS}`;
type Person = { id: string; name: string; avatar: string };
const P = Object.fromEntries(Object.entries(PEOPLE).map(([k, name]) => [k, { id: `@${k}:${HS}`, name, avatar: `mxc://demo/${k}.png` }])) as Record<Who, Person>;
const ONLINE = new Set(ONLINE_KEYS.map((k) => P[k].id));

// Times: today at hh:mm, or n days back.
function at(hm: string, daysAgo = 0) {
	const [h, m] = hm.split(':').map(Number);
	const d = new Date();
	d.setDate(d.getDate() - daysAgo);
	d.setHours(h, m, 0, 0);
	return d.getTime();
}

let seq = 0;
function ev(who: Who, ts: number, content: TContent, extra: Partial<TEvent> = {}): TEvent {
	const id = `$demo${++seq}`;
	const p = P[who];
	return {
		kind: 'event',
		id,
		eventId: id,
		senderId: p.id,
		senderName: p.name,
		senderAvatar: p.avatar,
		isOwn: p.id === ME,
		ts,
		content,
		edited: false,
		editable: p.id === ME,
		canReply: true,
		reactions: [],
		readBy: [],
		isLocal: false,
		...extra
	};
}
const preview = (c: TContent) => (c.type === 'text' ? c.body : c.type === 'media' ? (c.caption ?? 'Photo') : '');

/** One line of the dataset as an event, with its reactions, mentions and picture. */
function lineEvent(l: Line): TEvent {
	const ts = at(l.at, l.daysAgo);
	let content: TContent;
	if (l.image) {
		content = { type: 'media', kind: 'image', filename: l.image.file, caption: l.image.caption, media: { source: `demo:${l.image.file}`, mimetype: 'image/png', width: l.image.w, height: l.image.h, size: 200_000 } };
	} else {
		const mentions = l.mentions?.map((w) => P[w].id);
		let html: string | undefined;
		if (l.mentions?.length) {
			html = l.text!;
			for (const w of l.mentions) html = html.replaceAll(`@${P[w].name}`, `<a href="https://matrix.to/#/${P[w].id}">${P[w].name}</a>`);
		}
		content = { type: 'text', kind: 'text', body: l.text ?? '', html, mentions };
	}
	const reactions = Object.entries(l.reactions ?? {}).map(([key, who]) => ({ key, count: who!.length, senders: who!.map((w) => P[w].id), mine: who!.includes(ME_KEY as Who) }));
	return ev(l.who, ts, content, { reactions, edited: !!l.edited });
}

/** A room's lines as a timeline: day dividers, replies, threads. */
function timeline(lines: Line[], threads: Map<string, TItem[]>): TItem[] {
	const items: TItem[] = [{ kind: 'start', id: 'start' }];
	const events: TEvent[] = [];
	let lastDay = -1;
	for (const l of lines) {
		const days = l.daysAgo ?? 0;
		if (days !== lastDay) {
			items.push({ kind: 'day', id: `day${days}-${seq}`, ts: at('09:00', days) });
			lastDay = days;
		}
		const e = lineEvent(l);
		if (l.reply !== undefined) {
			const r = events[l.reply];
			e.replyTo = { eventId: r.eventId!, senderId: r.senderId, senderName: r.senderName, preview: preview(r.content), state: 'ready' };
		}
		if (l.thread?.length) {
			const replies = l.thread.map((t) => ({ ...lineEvent(t), threadRoot: e.eventId }));
			const last = replies[replies.length - 1];
			e.thread = { count: replies.length, latest: { eventId: last.eventId!, senderId: last.senderId, senderName: last.senderName, preview: preview(last.content), state: 'ready' } };
			threads.set(e.eventId!, [{ kind: 'start', id: 'start' }, e, ...replies]);
		}
		events.push(e);
		items.push(e);
	}
	const mine = [...events].reverse().find((e) => e.isOwn);
	if (mine) mine.readBy = ONLINE_KEYS.slice(0, 3).map((w) => ({ userId: P[w].id, ts: Date.now() }));
	return items;
}

// ---- rooms --------------------------------------------------------------------------------

type Fixture = { summary: RoomSummary; items: TItem[]; members: Who[] };
const unread = (messages = 0, notifications = 0, mentions = 0) => ({ messages, notifications, mentions, marked: false });
function summary(id: string, name: string, avatar: string | undefined, o: Partial<RoomSummary>, items: TItem[], members: Who[]): RoomSummary {
	const last = [...items].reverse().find((i): i is TEvent => i.kind === 'event');
	const c = last?.content;
	return {
		id,
		name,
		avatarUrl: avatar,
		isDm: false,
		isSpace: false,
		isEncrypted: true,
		isFavourite: false,
		isLowPriority: false,
		membership: 'joined',
		heroes: [],
		memberCount: members.length,
		unread: unread(),
		call: { active: false, participants: [] },
		pinned: [],
		latest: last && { senderId: last.senderId, senderName: last.senderName, isOwn: last.isOwn, text: c ? preview(c) : '', ts: last.ts, thumb: c?.type === 'media' ? c.media.source : undefined },
		...o
	};
}

const threads = new Map<string, TItem[]>();
const typingIn = new Map<string, string>();
const fixtures: Fixture[] = [
	...ROOMS.map((r): Fixture => {
		const items = timeline(r.lines, threads);
		const id = `!${r.key}:${HS}`;
		if (r.typing) typingIn.set(id, P[r.typing].id);
		const events = items.filter((i): i is TEvent => i.kind === 'event');
		return {
			members: r.members,
			items,
			summary: summary(id, r.name, r.avatar && `mxc://demo/${r.avatar}.png`, {
				topic: r.topic,
				unread: unread(r.unread?.count ?? 0, r.unread?.count ?? 0, r.unread?.mentions ?? 0),
				notificationMode: r.muted ? 'mute' : undefined,
				pinned: (r.pinned ?? []).map((i) => events[i]?.eventId).filter((x): x is string => !!x)
			}, items, r.members)
		};
	}),
	...DMS.map((d): Fixture => {
		const items = timeline(d.lines, threads);
		const p = P[d.with];
		return {
			members: [ME_KEY as Who, d.with],
			items,
			summary: summary(`!dm-${d.with}:${HS}`, p.name, p.avatar, { isDm: true, heroes: [{ userId: p.id, displayName: p.name, avatarUrl: p.avatar }], unread: unread(d.unread ?? 0, d.unread ?? 0) }, items, [ME_KEY as Who, d.with])
		};
	}),
	{
		members: [INVITE.from],
		items: [],
		summary: { ...summary(`!invite:${HS}`, INVITE.name, `mxc://demo/${INVITE.avatar}.png`, { topic: INVITE.topic, membership: 'invited', inviterId: P[INVITE.from].id, inviterName: P[INVITE.from].name }, [], [INVITE.from]), latest: undefined }
	},
	{
		// A bridge's space, as the WhatsApp bridge invites you to one.
		members: ['val'],
		items: [],
		summary: { ...summary(`!space-invite:${HS}`, 'Reading group', undefined, { isSpace: true, membership: 'invited', inviterId: P.val.id, inviterName: P.val.name }, [], ['val']), latest: undefined }
	}
];
// A chat whose latest event is a chat update: the message before it shows with updates hidden.
for (const f of fixtures) {
	const l = f.summary.latest;
	if (f.summary.id !== `!dm-kai:${HS}` || !l) continue;
	f.summary.lastMessage = l;
	f.summary.latest = { senderId: P.kai.id, senderName: P.kai.name, isOwn: false, text: `${P.kai.name} changed their profile picture`, ts: l.ts + 60_000, isEvent: true, update: true };
}
// Latest activity first, as the SDK orders the list.
fixtures.sort((a, b) => (b.summary.latest?.ts ?? Infinity) - (a.summary.latest?.ts ?? Infinity));
const everyone = Object.keys(P) as Who[];

const spaces: Space[] = SPACES.map((s) => ({ id: `!space-${s.key}:${HS}`, name: s.name, avatarUrl: `mxc://demo/${s.avatar}.png`, topic: s.topic, level: 0, descendants: s.rooms.map((r) => `!${r}:${HS}`), memberCount: everyone.length }));
const spaceSummaries: RoomSummary[] = spaces.map((s) => ({ ...summary(s.id, s.name, s.avatarUrl, { isSpace: true, topic: s.topic }, [], everyone), latest: undefined }));

const byId = new Map(fixtures.map((f) => [f.summary.id, f]));

// ---- the port -----------------------------------------------------------------------------

// The review viewer sets light or dark from outside the frame.
if (typeof window !== 'undefined')
	window.addEventListener('message', (e) => {
		const mode = (e.data as { demoTheme?: string } | null)?.demoTheme;
		if (mode === 'light' || mode === 'dark' || mode === 'system')
			void import('#lib/client/theme.svelte.ts').then(({ theme }) => theme.setMode(mode));
	});

export function createDemoPort(deliver: (ev: MessageEvent<FromWorker>) => void) {
	const subs = new Set<string>();
	// Two packs, with an emoji of the same name in each; one image is only a sticker.
	const faces = Object.values(P).slice(0, 3).map((p) => p.avatar);
	const accountData = new Map<string, unknown>([
		['im.ponies.user_emotes', { images: { wave: { url: faces[0] }, only_sticker: { url: faces[1], usage: ['sticker'] } } }],
		['im.ponies.emote_rooms', { rooms: { '!emoji:demo': { '': {} } } }]
	]);
	const roomPack = { pack: { display_name: 'Demo pack' }, images: { wave: { url: faces[2] } } };
	// Some people chose a name colour (MSC4522); most didn't.
	const tint = (on_light: string, on_dark: string) => ({ 'eu.she-a.color': { on_light, on_dark } });
	const profiles: Record<string, Record<string, unknown>> = { [P.val.id]: tint('#b4237a', '#f27ab9'), [P.nadia.id]: tint('#1f7a54', '#5fd49b') };
	/** Each timeline's version (`TimelineEvent`): its snapshot's, then each diff's. */
	const versions = new Map<string, number>();
	let version = 1;
	const stamp = (topic: string, data: unknown) => {
		const d = data as { kind?: string };
		if (!topic.startsWith('timeline:') || (d.kind !== 'snapshot' && d.kind !== 'diff')) return data;
		const base = versions.get(topic) ?? 0;
		const v = version++;
		versions.set(topic, v);
		return d.kind === 'snapshot' ? { ...d, v } : { ...d, base, v };
	};
	const emit = (topic: string, raw: unknown) => {
		const data = stamp(topic, raw);
		// Cloned, as postMessage would: the UI must never share the demo's own arrays.
		if (subs.has(topic)) queueMicrotask(() => deliver({ data: { t: 'ev', topic, data: structuredClone(data) } } as MessageEvent<FromWorker>));
	};
	const res = (id: number, value: unknown, ok = true) =>
		setTimeout(() => deliver({ data: ok ? { t: 'res', id, ok: true, value: structuredClone(value) } : { t: 'res', id, ok: false, error: String(value) } } as MessageEvent<FromWorker>), 5);

	function initial(topic: string): unknown {
		if (topic === 'session') return { status: 'ready', userId: ME, deviceId: 'DEMO', homeserver: `https://${HS}`, displayName: P[ME_KEY as Who].name, avatarUrl: P[ME_KEY as Who].avatar, sync: 'running', syncing: false };
		if (topic === 'settings') return {
			reactions: (accountData.get('network.aza.chat.reactions') as { reactions?: string[] })?.reactions ?? [],
			spaceOrder: (accountData.get('network.aza.chat.space_order') as { order?: string[] })?.order ?? [],
			privacy: accountData.get('network.aza.chat.privacy') ?? { readReceipts: true, typing: true, presence: true },
			ignored: []
		};
		if (topic === 'crypto') return { verification: 'verified', recovery: 'enabled', backup: 'enabled', hasOtherDevices: true };
		if (topic === 'verification') return { step: 'idle' };
		if (topic === 'spaces') return spaces;
		if (topic === 'rooms') return { kind: 'snapshot', order: [...fixtures.map((f) => f.summary.id), ...spaceSummaries.map((s) => s.id)], rooms: [...fixtures.map((f) => f.summary), ...spaceSummaries], loaded: true };
		if (topic.startsWith('typing:')) return typingIn.has(topic.slice(7)) ? [typingIn.get(topic.slice(7))] : [];
		if (topic.startsWith('timeline:')) {
			const [roomId, root] = topic.slice(9).split('|');
			const pinned = (byId.get(roomId)?.summary.pinned ?? []).map((id) => byId.get(roomId)!.items.find((i) => i.kind === 'event' && i.eventId === id)).filter(Boolean) as TItem[];
			const items = root === 'pinned' ? pinned : root ? (threads.get(root) ?? [{ kind: 'start', id: 'start' }]) : (byId.get(roomId)?.items ?? []);
			return { kind: 'snapshot', items, pagination: 'start' };
		}
		return undefined;
	}

	const members = (roomId: string): Member[] =>
		(byId.get(roomId)?.members ?? everyone).map((k) => ({ userId: P[k].id, displayName: P[k].name, avatarUrl: P[k].avatar, membership: 'join', powerLevel: k === 'nadia' ? 100 : 0, role: k === 'nadia' ? 'admin' : 'user', ambiguous: false }));

	function timelineOf(roomId: string, root?: string) {
		return root ? (threads.get(root) ?? []) : (byId.get(roomId)?.items ?? []);
	}
	function pushOwn(roomId: string, root: string | undefined, content: TContent, replyTo?: string) {
		const list = timelineOf(roomId, root);
		const target = replyTo ? list.find((i): i is TEvent => i.kind === 'event' && i.eventId === replyTo) : undefined;
		const e = ev(ME_KEY as Who, Date.now(), content, {
			threadRoot: root,
			isLocal: true,
			replyTo: target && { eventId: target.eventId!, senderId: target.senderId, senderName: target.senderName, preview: target.content.type === 'text' ? target.content.body : 'Photo', state: 'ready' }
		});
		list.push(e);
		emit(root ? `timeline:${roomId}|${root}` : `timeline:${roomId}`, { kind: 'diff', ops: [{ op: 'pushBack', value: e }] });
	}

	/** Files you've sent, by source. */
	const sent = new Map<string, Blob>();

	const emoteHtml = (a: { body: string; emotes?: Record<string, string> }) =>
		a.emotes && a.body.replace(/:([a-z0-9_-]+):/gi, (all, c) => (a.emotes![c] ? `<img data-mx-emoticon src="${a.emotes![c]}" alt="${all}" title="${all}" height="32" />` : all));

	async function handle(method: string, arg: any): Promise<unknown> {
		switch (method) {
			case 'media':
				if (sent.has(arg.source)) return { data: await sent.get(arg.source)!.arrayBuffer() };
				if (typeof arg.source === 'string' && arg.source.startsWith('demo:')) {
					const r = await fetch(photo(arg.source.slice(5)));
					return { data: await r.arrayBuffer(), mimetype: 'image/png' };
				}
				throw new Error('No such media');
			case 'mxcThumbnail': {
				const r = await fetch(photo(arg.mxc.replace('mxc://demo/', '')));
				return { data: await r.arrayBuffer() };
			}
			case 'api': {
				const path: string = arg.path;
				if (path.includes('/state/im.ponies.room_emotes/')) return structuredClone(roomPack);
				if (path.includes('/presence/')) {
					const id = decodeURIComponent(path.split('/presence/')[1].split('/')[0]);
					return { presence: ONLINE.has(id) ? 'online' : 'offline', currently_active: true };
				}
				if (path.endsWith('/account_data/m.fully_read')) return {};
				if (path.includes('/profile/')) {
					// Extended profile fields, kept for the session: some people chose a name colour.
					const [id, key] = path.split('/profile/')[1].split('/').map(decodeURIComponent);
					const fields = (profiles[id] ??= {});
					if (!key) return fields;
					if (arg.method === 'PUT') fields[key] = (arg.body as Record<string, unknown>)[key];
					else if (arg.method === 'DELETE') delete fields[key];
					return {};
				}
				if (path.endsWith('/state')) {
					const id = decodeURIComponent(path.split('/rooms/')[1].split('/')[0]);
					const r = byId.get(id)?.summary ?? spaceSummaries.find((s) => s.id === id);
					if (!r) return [];
					const st = (type: string, content: Record<string, unknown>, state_key = '') => ({ type, state_key, sender: P.nadia.id, content });
					return [
						st('m.room.name', { name: r.name }),
						st('m.room.topic', { topic: r.topic ?? '' }),
						...(r.avatarUrl ? [st('m.room.avatar', { url: r.avatarUrl })] : []),
						st('m.room.join_rules', { join_rule: 'invite' }),
						st('m.room.history_visibility', { history_visibility: 'shared' }),
						st('m.room.encryption', { algorithm: 'm.megolm.v1.aes-sha2' }),
						st('m.room.canonical_alias', { alias: `#${r.name}:${HS}` }),
						st('m.room.power_levels', { users: { [P.nadia.id]: 100 }, users_default: 0, events_default: 0, invite: 0, kick: 50, ban: 50, redact: 50, state_default: 50 })
					];
				}
				if (path.endsWith('/devices'))
					return {
						devices: [
							{ device_id: 'DEMO', display_name: 'Chat on Safari', last_seen_ts: Date.now(), last_seen_ip: '203.0.113.7' },
							{ device_id: 'PHONE', display_name: 'Chat on iPhone', last_seen_ts: Date.now() - 3_600_000, last_seen_ip: '198.51.100.24' },
							{ device_id: 'LAPTOP', display_name: 'Element on Firefox', last_seen_ts: Date.now() - 9 * 86_400_000, last_seen_ip: '192.0.2.55' }
						]
					};
				if (path.includes('/publicRooms'))
					return {
						chunk: [
							['logic', 'Proofs, models and the occasional paradox', 'manifold.png', 312],
							['ethics', 'What we owe each other, argued politely', 'agora.png', 188],
							['astro-ph', 'Papers from the arXiv, discussed', 'quanta.png', 141],
							['category-theory-café', 'Arrows, all the way down', 'category.png', 57]
						].map(([n, topic, img, count]) => ({ room_id: `!pub-${n}:${HS}`, name: n, topic, avatar_url: `mxc://demo/${img}`, num_joined_members: count, canonical_alias: `#${n}:${HS}`, world_readable: true, guest_can_join: false, join_rule: 'public' }))
					};
				if (path.includes('/directory/list/room/')) return { visibility: 'private' };
				if (path.includes('/joined_members')) return { joined: {} };
				return {};
			}
			case 'members':
				return members(arg);
			case 'roomPacks': return [];
			case 'isBridged': return false;
			case 'permissions':
				return { canSend: true, canRedactOther: true, canInvite: true, canKick: true, canBan: true, canPin: true, canStartCall: true, canChangeName: true, canChangeTopic: true };
			case 'profile': {
				const p = Object.values(P).find((x) => x.id === arg);
				return { userId: arg, displayName: p?.name, avatarUrl: p?.avatar };
			}
			case 'send':
				pushOwn(arg.roomId, arg.threadRoot, { type: 'text', kind: arg.kind ?? 'text', body: arg.body, html: emoteHtml(arg) }, arg.replyTo);
				return;
			case 'sendSticker':
				sent.set(arg.url, await fetch(photo(arg.url.replace('mxc://demo/', ''))).then((r) => r.blob()));
				pushOwn(arg.roomId, arg.threadRoot, { type: 'media', kind: 'sticker', filename: arg.body, media: { source: arg.url, width: 160, height: 160 } }, arg.replyTo);
				return;
			case 'sendAttachment': {
				const source = `sent:${arg.localId}`;
				sent.set(source, new Blob([arg.data], { type: arg.mimetype }));
				pushOwn(arg.roomId, arg.threadRoot, { type: 'media', kind: arg.kind, filename: arg.filename, caption: arg.caption, media: { source, mimetype: arg.mimetype, width: arg.width, height: arg.height, size: arg.data.byteLength, animated: arg.animated || arg.mimetype === 'image/gif' } }, arg.replyTo);
				return;
			}
			case 'edit': {
				const list = timelineOf(arg.roomId, arg.threadRoot);
				const index = list.findIndex((i) => i.id === arg.itemId);
				const e = list[index];
				if (e?.kind !== 'event') return;
				const content: TContent = e.content.type === 'media' ? { ...e.content, caption: arg.body } : { type: 'text', kind: 'text', body: arg.body, html: emoteHtml(arg) };
				const copy: TEvent = { ...e, content, edited: true };
				list[index] = copy;
				emit(arg.threadRoot ? `timeline:${arg.roomId}|${arg.threadRoot}` : `timeline:${arg.roomId}`, { kind: 'diff', ops: [{ op: 'set', index, value: copy }] });
				return;
			}
			case 'react': {
				const e = timelineOf(arg.roomId, arg.threadRoot).find((i): i is TEvent => i.kind === 'event' && i.id === arg.itemId);
				if (!e) return;
				const r = e.reactions.find((x) => x.key === arg.key);
				if (r?.mine) {
					r.count--;
					r.mine = false;
					r.senders = r.senders.filter((s) => s !== ME);
				} else if (r) {
					r.count++;
					r.mine = true;
					r.senders = [ME, ...r.senders];
				} else e.reactions = [...e.reactions, { key: arg.key, count: 1, senders: [ME], mine: true }];
				e.reactions = e.reactions.filter((x) => x.count > 0).map((x) => ({ ...x }));
				const list = timelineOf(arg.roomId, arg.threadRoot);
				const index = list.indexOf(e);
				const copy = { ...e };
				list[index] = copy;
				emit(arg.threadRoot ? `timeline:${arg.roomId}|${arg.threadRoot}` : `timeline:${arg.roomId}`, { kind: 'diff', ops: [{ op: 'set', index, value: copy }] });
				return;
			}
			case 'roomPreview': return timelineOf(arg).slice(-12);
			case 'searchPage':
			case 'searchMessages': {
				const words = String(arg.term).toLowerCase().split(/\s+/).filter(Boolean);
				if (!words.length) return method === 'searchPage' ? { hits: [], pending: false, more: false } : [];
				const matches = [...byId.keys()]
					.filter((id) => !arg.roomIds || arg.roomIds.includes(id))
					.flatMap((roomId) =>
						timelineOf(roomId)
							.filter((i): i is TEvent => i.kind === 'event' && !!i.eventId && i.content.type === 'text' && words.every((w) => (i.content as { body: string }).body.toLowerCase().includes(w)))
							.map((e) => ({ roomId, cursor: e.eventId!, eventId: e.eventId!, senderId: e.senderId, senderName: e.senderName, senderAvatar: e.senderAvatar, ts: e.ts, text: (e.content as { body: string }).body }))
					)
					.sort((a, b) => b.ts - a.ts);
				const start = arg.before ? matches.findIndex((h) => h.cursor === arg.before) + 1 : 0;
				const end = start + (arg.limit ?? 100);
				const hits = matches.slice(start, end);
				return method === 'searchPage' ? { hits, more: end < matches.length, pending: false } : hits;
			}
			case 'paginate':
			case 'paginateForward':
				return true;
			case 'timelineSnapshot': {
				const data = initial(arg.topic);
				if (data !== undefined) emit(arg.topic, data);
				return;
			}
			case 'getAccountData':
				return structuredClone(accountData.get(arg));
			case 'setAccountData':
				accountData.set(arg.type, structuredClone(arg.content));
				if (arg.type.startsWith('network.aza.chat.')) emit('settings', initial('settings'));
				return undefined;
			case 'ignoredUsers':
				return [];
			case 'notificationSettings':
				return { groups: 'mentions', dms: 'all', userMention: true, roomMention: true, invites: true, calls: true, keywords: [] };
			case 'permalink':
				return `https://matrix.to/#/${arg.roomId}`;
			case 'searchUsers':
				return Object.values(P).filter((p) => p.name.toLowerCase().includes(String(arg.term).toLowerCase())).map((p) => ({ userId: p.id, displayName: p.name, avatarUrl: p.avatar }));
			case 'leftRooms':
			case 'spaceChildren':
				return [];
			case 'accountUrl':
				return undefined;
			case 'startCall':
				throw new Error('Calls need a real homeserver; the demo has none to call through.');
			default:
				// Everything else (settings changes, typing, read markers…) succeeds and does nothing.
				return undefined;
		}
	}

	return {
		postMessage(m: ToWorker) {
			if (m.t === 'sub') {
				subs.add(m.topic);
				const data = initial(m.topic);
				if (data !== undefined) emit(m.topic, data);
			} else if (m.t === 'unsub') subs.delete(m.topic);
			else if (m.t === 'req') handle(m.method, m.arg).then((v) => res(m.id, v), (e) => res(m.id, e?.message ?? e, false));
		}
	};
}
