// Demo mode: an in-tab stand-in for the SDK worker, speaking the same protocol with fixture data.
// For looking at the UI without an account: run or build with VITE_DEMO=1. Never in a normal
// build: the bridge only imports this module when the flag is set, so it and its photos stay out.

import type { FromWorker, Member, RoomSummary, Space, TContent, TEvent, TItem, ToWorker } from '#lib/protocol.ts';

const photos = import.meta.glob<string>('./img/*.jpg', { eager: true, query: '?url', import: 'default' });
const photo = (file: string) => photos[`./img/${file}`];

const HS = 'aza.network';
const ME = `@alex:${HS}`;
type Person = { id: string; name: string; avatar: string };
const P: Record<string, Person> = Object.fromEntries(
	(
		[
			['alex', 'Alex'],
			['maya', 'Maya Chen'],
			['jonah', 'Jonah Reid'],
			['priya', 'Priya Nair'],
			['leo', 'Leo Park'],
			['sam', 'Sam Okafor']
		] as const
	).map(([k, name]) => [k, { id: `@${k}:${HS}`, name, avatar: `mxc://demo/${k}.jpg` }])
);
const ONLINE = new Set([P.maya.id, P.jonah.id, P.priya.id]);

const img = (file: string, w = 1000, h = 777): TContent => ({
	type: 'media',
	kind: 'image',
	filename: file,
	media: { source: `demo:${file}`, mimetype: 'image/jpeg', width: w, height: h, size: 150_000 }
});
const text = (body: string, mentions?: string[]): TContent => ({ type: 'text', kind: 'text', body, mentions });

// Times: today at hh:mm, or n days back.
function at(hm: string, daysAgo = 0) {
	const [h, m] = hm.split(':').map(Number);
	const d = new Date();
	d.setDate(d.getDate() - daysAgo);
	d.setHours(h, m, 0, 0);
	return d.getTime();
}

let seq = 0;
function ev(who: keyof typeof P, ts: number, content: TContent, extra: Partial<TEvent> = {}): TEvent {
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
const notice = (who: keyof typeof P, ts: number, t: string) => ev(who, ts, { type: 'notice', text: t, userId: P[who].id });
const react = (key: string, ...who: (keyof typeof P)[]) => ({ key, count: who.length, senders: who.map((w) => P[w].id), mine: who.includes('alex') });
const reads = (...who: (keyof typeof P)[]) => who.map((w) => ({ userId: P[w].id, ts: Date.now() }));
const day = (daysAgo: number): TItem => ({ kind: 'day', id: `day${daysAgo}`, ts: at('09:00', daysAgo) });

// ---- the #offsite room, with a thread on Jonah's question -----------------------------------

const hike = ev('jonah', at('10:44'), text('Who’s in for the hike on day two?'));
const hikeReplies = [
	ev('maya', at('10:46'), text('Me! I’ll bring snacks.'), { threadRoot: hike.eventId }),
	ev('priya', at('10:51'), text('In, if we start before 9.'), { threadRoot: hike.eventId }),
	ev('leo', at('10:55'), text('I’ll drive the four of us.'), { threadRoot: hike.eventId }),
	ev('maya', at('10:58'), text('🙌'), { threadRoot: hike.eventId, jumbo: true })
];
hike.thread = { count: 4, latest: { eventId: hikeReplies[3].eventId!, senderId: P.maya.id, senderName: P.maya.name, preview: '🙌', state: 'ready' } };

const shortlist = ev('leo', at('18:20', 1), text('Shortlist for the March offsite. Two finalists:'));
const fjordPhoto = ev('leo', at('18:20', 1), { ...img('p1015.jpg'), caption: undefined } as TContent);
const canalPhoto = ev('leo', at('18:21', 1), img('p164.jpg'));
const fjord = ev('maya', at('18:24', 1), text('Fjord. Obviously.'), { reactions: [react('❤️', 'priya', 'jonah', 'alex')] });
const booked = ev('priya', at('10:31'), text('Booked the fjord for 14–18 March 🎉'), { reactions: [react('🎉', 'maya', 'jonah', 'leo', 'alex', 'sam')] });
const trailhead = ev('priya', at('10:33'), { ...img('p1043.jpg'), caption: 'The lodge sent this from the trailhead 😍' } as TContent);
const snacks = ev('maya', at('10:46'), text('Me! I’ll bring snacks.'), {
	replyTo: { eventId: hike.eventId!, senderId: P.jonah.id, senderName: P.jonah.name, preview: 'Who’s in for the hike on day two?', state: 'ready' },
	reactions: [react('🙌', 'alex', 'priya'), react('🥾', 'leo')]
});
const boat = ev('alex', at('10:49'), text('Booked the boat to Pulpit Rock for day three.'), { edited: true });
const crit = ev('alex', at('10:49'), text('We’ll need a room for the design crit too.'));
const studio = ev('maya', at('10:52'), {
	...text('Done, the lodge has a studio with a projector. @Alex can you bring the HDMI adapter?', [ME]),
	html: `Done, the lodge has a studio with a projector. <a href="https://matrix.to/#/${ME}">Alex</a> can you bring the HDMI adapter?`
} as TContent);
const perfect = ev('alex', at('10:53'), text('Perfect 🙌'), { readBy: reads('maya', 'priya', 'jonah') });
const offsite: TItem[] = [
	{ kind: 'start', id: 'start' },
	day(1),
	notice('sam', at('18:02', 1), 'Sam Okafor joined'),
	notice('leo', at('18:03', 1), 'Leo Park changed the topic to “March offsite planning”'),
	notice('leo', at('18:03', 1), 'Leo Park changed the room avatar'),
	shortlist,
	fjordPhoto,
	canalPhoto,
	fjord,
	day(0),
	booked,
	trailhead,
	hike,
	snacks,
	boat,
	crit,
	studio,
	perfect
];

function simple(lines: [keyof typeof P, string, string][], daysAgo = 0): TItem[] {
	return [{ kind: 'start', id: 'start' }, day(daysAgo), ...lines.map(([w, t, b]) => ev(w, at(t, daysAgo), text(b)))];
}

// ---- rooms --------------------------------------------------------------------------------

type Fixture = { summary: RoomSummary; items: TItem[]; members: (keyof typeof P)[] };
const unread = (messages = 0, notifications = 0, mentions = 0) => ({ messages, notifications, mentions, marked: false });
function room(id: string, name: string, avatar: string | undefined, o: Partial<RoomSummary>, items: TItem[], members: (keyof typeof P)[]): Fixture {
	const last = [...items].reverse().find((i): i is TEvent => i.kind === 'event');
	const c = last?.content;
	const preview = c?.type === 'text' ? c.body : c?.type === 'media' ? (c.caption ?? 'Photo') : '';
	return {
		members,
		items,
		summary: {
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
			latest: last && { senderId: last.senderId, senderName: last.senderName, isOwn: last.isOwn, text: preview, ts: last.ts, thumb: c?.type === 'media' ? c.media.source : undefined },
			...o
		}
	};
}
function dm(who: keyof typeof P, o: Partial<RoomSummary>, items: TItem[]): Fixture {
	const f = room(`!dm-${who}:${HS}`, P[who].name, P[who].avatar, { isDm: true, heroes: [{ userId: P[who].id, displayName: P[who].name, avatarUrl: P[who].avatar }], ...o }, items, ['alex', who]);
	return f;
}

const everyone: (keyof typeof P)[] = ['alex', 'maya', 'jonah', 'priya', 'leo', 'sam'];
const fixtures: Fixture[] = [
	room(`!offsite:${HS}`, 'offsite', 'mxc://demo/p1050.jpg', { topic: 'March offsite planning', unread: unread(4, 4, 1), pinned: [booked.eventId!] }, offsite, everyone),
	room(`!general:${HS}`, 'general', 'mxc://demo/p1060.jpg', { topic: 'Anything and everything', unread: unread(3, 3) }, simple([['jonah', '10:40', 'Morning all'], ['priya', '10:48', 'Coffee machine is fixed ☕️'], ['sam', '10:51', 'Lunch at 1?']]), everyone),
	dm('maya', { unread: unread(1, 1) }, simple([['alex', '10:30', 'Are you bringing the good tent?'], ['maya', '10:47', 'Packing for the fjord 🏔️']])),
	dm('jonah', {}, simple([['jonah', '10:20', 'Can we get a boat out to Pulpit Rock?'], ['alex', '10:40', 'Asking the lodge now']])),
	room(`!design:${HS}`, 'design', 'mxc://demo/p106.jpg', { topic: 'Crits, references, Figma links', unread: unread(5, 5, 2) }, simple([['maya', '09:55', 'New sidebar is up for review'], ['maya', '10:12', '@Alex can you review the rail?']]), ['alex', 'maya', 'jonah', 'priya']),
	room(`!standup:${HS}`, 'standup', undefined, { topic: 'Daily at 9:30', call: { active: true, participants: [P.maya.id, P.jonah.id, P.leo.id] } }, simple([['leo', '09:30', 'Call started']]), everyone),
	room(`!releases:${HS}`, 'releases', 'mxc://demo/p1067.jpg', {}, [{ kind: 'start', id: 'start' }, day(2), ev('priya', at('16:10', 2), img('p1080.jpg'))], everyone),
	dm('priya', {}, simple([['priya', '17:02', 'Here’s the itinerary draft'], ['alex', '17:05', 'Thanks!']], 1)),
	room(`!homelab:${HS}`, 'homelab', 'mxc://demo/p1059.jpg', { notificationMode: 'mute' }, simple([['leo', '08:12', 'nas-01 rebooted fine']], 3), ['alex', 'leo', 'sam']),
	room(`!offtopic:${HS}`, 'off-topic', 'mxc://demo/p1025.jpg', { unread: unread(2, 2, 1) }, simple([['sam', '09:40', 'Who stole my stapler'], ['sam', '09:41', '@Alex was it you']]), ['alex', 'sam', 'leo']),
	room(`!plarza-dev:${HS}`, 'plarza-dev', 'mxc://demo/p1039.jpg', {}, simple([['leo', '15:00', 'Worker deployed']], 1), ['alex', 'leo']),
	{ ...dm('sam', { membership: 'invited', inviterId: P.sam.id, inviterName: P.sam.name, latest: undefined }, []), members: ['sam'] }
];

const spaceDefs: { id: string; name: string; avatar: string; rooms: string[] }[] = [
	{ id: `!space-aza:${HS}`, name: 'aza', avatar: 'mxc://demo/p1043.jpg', rooms: ['offsite', 'general', 'design', 'standup', 'releases', 'homelab'].map((r) => `!${r}:${HS}`) },
	{ id: `!space-plarza:${HS}`, name: 'Plarza', avatar: 'mxc://demo/p1069.jpg', rooms: [`!offtopic:${HS}`, `!plarza-dev:${HS}`] },
	{ id: `!space-homelab:${HS}`, name: 'Homelab', avatar: 'mxc://demo/p1074.jpg', rooms: [`!homelab:${HS}`] },
	{ id: `!space-climb:${HS}`, name: 'Climbing', avatar: 'mxc://demo/p1015.jpg', rooms: [] },
	{ id: `!space-books:${HS}`, name: 'Book club', avatar: 'mxc://demo/p1062.jpg', rooms: [] }
];
const spaces: Space[] = spaceDefs.map((s) => ({ id: s.id, name: s.name, avatarUrl: s.avatar, level: 0, descendants: s.rooms, memberCount: 6 }));
const spaceSummaries: RoomSummary[] = spaceDefs.map((s) => ({
	...room(s.id, s.name, s.avatar, { isSpace: true }, [], everyone).summary,
	latest: undefined
}));

const byId = new Map(fixtures.map((f) => [f.summary.id, f]));
const threads = new Map<string, TItem[]>([[hike.eventId!, [{ kind: 'start', id: 'start' }, hike, ...hikeReplies]]]);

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
	const emit = (topic: string, data: unknown) => {
		// Cloned, as postMessage would: the UI must never share the demo's own arrays.
		if (subs.has(topic)) queueMicrotask(() => deliver({ data: { t: 'ev', topic, data: structuredClone(data) } } as MessageEvent<FromWorker>));
	};
	const res = (id: number, value: unknown, ok = true) =>
		setTimeout(() => deliver({ data: ok ? { t: 'res', id, ok: true, value: structuredClone(value) } : { t: 'res', id, ok: false, error: String(value) } } as MessageEvent<FromWorker>), 5);

	function initial(topic: string): unknown {
		if (topic === 'session') return { status: 'ready', userId: ME, deviceId: 'DEMO', homeserver: `https://${HS}`, displayName: P.alex.name, avatarUrl: P.alex.avatar, sync: 'running', syncing: false };
		if (topic === 'crypto') return { verification: 'verified', recovery: 'enabled', backup: 'enabled', hasOtherDevices: true };
		if (topic === 'verification') return { step: 'idle' };
		if (topic === 'spaces') return spaces;
		if (topic === 'rooms') return { kind: 'snapshot', order: [...fixtures.map((f) => f.summary.id), ...spaceSummaries.map((s) => s.id)], rooms: [...fixtures.map((f) => f.summary), ...spaceSummaries], loaded: true };
		if (topic.startsWith('typing:')) return topic === `typing:!offsite:${HS}` ? [P.jonah.id] : [];
		if (topic.startsWith('timeline:')) {
			const [roomId, root] = topic.slice(9).split('|');
			const pinned = (byId.get(roomId)?.summary.pinned ?? []).map((id) => byId.get(roomId)!.items.find((i) => i.kind === 'event' && i.eventId === id)).filter(Boolean) as TItem[];
			const items = root === 'pinned' ? pinned : root ? (threads.get(root) ?? [{ kind: 'start', id: 'start' }]) : (byId.get(roomId)?.items ?? []);
			return { kind: 'snapshot', items, pagination: 'start' };
		}
		return undefined;
	}

	const members = (roomId: string): Member[] =>
		(byId.get(roomId)?.members ?? everyone).map((k, i) => ({ userId: P[k].id, displayName: P[k].name, avatarUrl: P[k].avatar, membership: 'join', powerLevel: i === 1 ? 100 : 0, role: i === 1 ? 'admin' : 'user', ambiguous: false }));

	function timelineOf(roomId: string, root?: string) {
		return root ? (threads.get(root) ?? []) : (byId.get(roomId)?.items ?? []);
	}
	function pushOwn(roomId: string, root: string | undefined, content: TContent, replyTo?: string) {
		const list = timelineOf(roomId, root);
		const target = replyTo ? list.find((i): i is TEvent => i.kind === 'event' && i.eventId === replyTo) : undefined;
		const e = ev('alex', Date.now(), content, {
			threadRoot: root,
			isLocal: true,
			replyTo: target && { eventId: target.eventId!, senderId: target.senderId, senderName: target.senderName, preview: target.content.type === 'text' ? target.content.body : 'Photo', state: 'ready' }
		});
		list.push(e);
		emit(root ? `timeline:${roomId}|${root}` : `timeline:${roomId}`, { kind: 'diff', ops: [{ op: 'pushBack', item: e }] });
	}

	async function handle(method: string, arg: any): Promise<unknown> {
		switch (method) {
			case 'media':
				if (typeof arg.source === 'string' && arg.source.startsWith('demo:')) {
					const r = await fetch(photo(arg.source.slice(5)));
					return { data: await r.arrayBuffer(), mimetype: 'image/jpeg' };
				}
				throw new Error('No such media');
			case 'mxcThumbnail': {
				const r = await fetch(photo(arg.mxc.replace('mxc://demo/', '')));
				return { data: await r.arrayBuffer() };
			}
			case 'api': {
				const path: string = arg.path;
				if (path.includes('/presence/')) {
					const id = decodeURIComponent(path.split('/presence/')[1].split('/')[0]);
					return { presence: ONLINE.has(id) ? 'online' : 'offline', currently_active: true };
				}
				if (path.endsWith('/account_data/m.fully_read')) return path.includes(encodeURIComponent(`!offsite:${HS}`)) ? { event_id: hike.eventId } : {};
				if (path.includes('/profile/')) return {};
				if (path.endsWith('/state')) {
					const id = decodeURIComponent(path.split('/rooms/')[1].split('/')[0]);
					const r = byId.get(id)?.summary ?? spaceSummaries.find((s) => s.id === id);
					if (!r) return [];
					const st = (type: string, content: Record<string, unknown>, state_key = '') => ({ type, state_key, sender: P.maya.id, content });
					return [
						st('m.room.name', { name: r.name }),
						st('m.room.topic', { topic: r.topic ?? '' }),
						...(r.avatarUrl ? [st('m.room.avatar', { url: r.avatarUrl })] : []),
						st('m.room.join_rules', { join_rule: 'invite' }),
						st('m.room.history_visibility', { history_visibility: 'shared' }),
						st('m.room.encryption', { algorithm: 'm.megolm.v1.aes-sha2' }),
						st('m.room.canonical_alias', { alias: `#${r.name}:${HS}` }),
						st('m.room.power_levels', { users: { [P.maya.id]: 100 }, users_default: 0, events_default: 0, invite: 0, kick: 50, ban: 50, redact: 50, state_default: 50 })
					];
				}
				if (path.endsWith('/devices'))
					return {
						devices: [
							{ device_id: 'DEMO', display_name: 'Chat on Safari', last_seen_ts: Date.now(), last_seen_ip: '203.0.113.7' },
							{ device_id: 'PHONE', display_name: 'Chat on iPhone', last_seen_ts: Date.now() - 3_600_000, last_seen_ip: '10.0.0.4' },
							{ device_id: 'LAPTOP', display_name: 'Element on Firefox', last_seen_ts: Date.now() - 9 * 86_400_000, last_seen_ip: '81.2.69.160' }
						]
					};
				if (path.includes('/publicRooms'))
					return {
						chunk: [
							['design-crits', 'Weekly crits, all welcome', 'p106.jpg', 214],
							['homelab', 'Servers, networks and the occasional fire', 'p1059.jpg', 88],
							['climbing', 'Gym sessions and trips', 'p1015.jpg', 41],
							['book-club', 'One book a month', 'p1062.jpg', 19]
						].map(([n, topic, img, count]) => ({ room_id: `!pub-${n}:${HS}`, name: n, topic, avatar_url: `mxc://demo/${img}`, num_joined_members: count, canonical_alias: `#${n}:${HS}`, world_readable: true, guest_can_join: false, join_rule: 'public' }))
					};
				if (path.includes('/directory/list/room/')) return { visibility: 'private' };
				if (path.includes('/joined_members')) return { joined: {} };
				return {};
			}
			case 'members':
				return members(arg);
			case 'permissions':
				return { canSend: true, canRedactOther: true, canInvite: true, canKick: true, canBan: true, canPin: true, canStartCall: true, canChangeName: true, canChangeTopic: true };
			case 'profile': {
				const p = Object.values(P).find((x) => x.id === arg);
				return { userId: arg, displayName: p?.name, avatarUrl: p?.avatar };
			}
			case 'send':
				pushOwn(arg.roomId, arg.threadRoot, { type: 'text', kind: arg.kind ?? 'text', body: arg.body }, arg.replyTo);
				return;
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
				emit(arg.threadRoot ? `timeline:${arg.roomId}|${arg.threadRoot}` : `timeline:${arg.roomId}`, { kind: 'diff', ops: [{ op: 'set', index, item: copy }] });
				return;
			}
			case 'searchRoom': {
				const term = String(arg.term).toLowerCase();
				const results = timelineOf(arg.roomId)
					.filter((i): i is TEvent => i.kind === 'event' && i.content.type === 'text' && i.content.body.toLowerCase().includes(term))
					.reverse();
				const topic = `search:${arg.id}`;
				emit(topic, { results, scanned: timelineOf(arg.roomId).length, done: true, complete: true });
				await new Promise((r) => setTimeout(r, 120));
				return;
			}
			case 'paginate':
			case 'paginateForward':
				return true;
			case 'getAccountData':
				return undefined;
			case 'recentEmojis':
				return ['👍', '❤️', '😂', '🙌', '🎉'];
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
