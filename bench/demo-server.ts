// The demo's world (src/lib/demo/data.ts) behind the Matrix client-server API, in memory: enough of a
// homeserver for the iPhone and web apps to sign in, sync, read back, send, react, reply in threads
// and search, on this machine with nothing else running. Everyone is made up. Not for tests of the
// engine: those run against vmhs (tests/homeserver.ts).
//
//   bun bench/demo-server.ts [port]     then sign in as `jules`, any password
//   POST /demo/say {room, who, text}    someone writes; {typing: true} types; {read: true} reads
//   POST /demo/refuse {on}              messages sent are refused, or taken again
//   POST /demo/offline {seconds}        nobody answers for so long
//   POST /demo/slow {seconds}           uploads take that much longer
//   DEMO_EMPTY=1                        an account with no chats
import { readFileSync } from 'node:fs';
import { FROM, numbered, past } from './demo-long.ts';
import { DMS, INVITE, ME, ONLINE, PEOPLE, ROOMS, SERVER, SPACES, type Line, type Who } from '../src/lib/demo/data.ts';

const img = new URL('../src/lib/demo/img/', import.meta.url).pathname;
const id = (w: string) => `@${w}:${SERVER}`;
const me = id(ME);
type Ev = { event_id: string; type: string; sender: string; origin_server_ts: number; content: any; state_key?: string; unsigned?: any; at: number };
interface Room { id: string; events: Ev[]; state: Map<string, Ev>; data: Record<string, any>; receipts: Record<string, any>; typing: string[]; changed: number; made: number; invite?: boolean; long?: number; head?: number }
const rooms = new Map<string, Room>();
const account: Record<string, any> = {}, media = new Map<string, { bytes: Uint8Array; type: string }>(), names = new Map<string, any>();
const keys = { devices: {} as Record<string, any>, master: undefined as any, self: undefined as any, user: undefined as any, backup: undefined as any, stored: { rooms: {} as any } };
let clock = 1, n = 0, wake: (() => void)[] = [];
const changed = () => { const w = wake; wake = []; w.forEach((f) => f()); };
const at = (hm: string, days = 0) => { const [h, m] = hm.split(':').map(Number), d = new Date(); d.setDate(d.getDate() - days); d.setHours(h, m, 0, 0); return Math.min(d.getTime(), Date.now() - 60_000); };

function room(key: string): Room {
	const r: Room = { id: `!${key}:${SERVER}`, events: [], state: new Map(), data: {}, receipts: {}, typing: [], changed: clock, made: clock };
	rooms.set(r.id, r);
	return r;
}
function put(r: Room, type: string, sender: string, content: any, ts = Date.now(), state_key?: string, txn?: string): Ev {
	const e: Ev = { event_id: `$${(++n).toString(36).padStart(6, '0')}demo`, type, sender, origin_server_ts: ts, content, at: ++clock };
	if (state_key !== undefined) { e.state_key = state_key; r.state.set(`${type}|${state_key}`, e); }
	if (txn) e.unsigned = { transaction_id: txn };
	if (type === 'm.room.redaction') { const t = r.events.find((x) => x.event_id === content.redacts); if (t) { t.content = {}; t.unsigned = { redacted_because: e }; } }
	r.events.push(e); r.changed = clock; changed();
	return e;
}
function picture(file: string) {
	const key = `demo-${file}`;
	if (!media.has(key)) media.set(key, { bytes: readFileSync(img + file), type: 'image/png' });
	return `mxc://${SERVER}/${key}`;
}
for (const [w, name] of Object.entries(PEOPLE)) names.set(id(w), { displayname: name, avatar_url: picture(`${w}.png`) });
const join = (r: Room, w: string, ts: number, membership = 'join') => put(r, 'm.room.member', id(w), { membership, ...names.get(id(w)) }, ts, id(w));

function start(r: Room, owner: Who, members: Who[], opts: { name?: string; topic?: string; avatar?: string; type?: string }, ts: number) {
	put(r, 'm.room.create', id(owner), { room_version: '11', ...(opts.type ? { type: opts.type } : {}) }, ts, '');
	join(r, owner, ts);
	put(r, 'm.room.power_levels', id(owner), { users: { [id(owner)]: 100, [me]: 50 }, state_default: 50, events_default: 0 }, ts, '');
	if (opts.name) put(r, 'm.room.name', id(owner), { name: opts.name }, ts, '');
	if (opts.topic) put(r, 'm.room.topic', id(owner), { topic: opts.topic }, ts, '');
	if (opts.avatar) put(r, 'm.room.avatar', id(owner), { url: picture(`${opts.avatar}.png`) }, ts, '');
	for (const w of new Set([...members, ME])) if (w !== owner) join(r, w, ts);
}
function said(l: Line, relates?: any) {
	const html = l.mentions?.reduce((t, w) => t.replaceAll(`@${PEOPLE[w]}`, `<a href="https://matrix.to/#/${id(w)}">@${PEOPLE[w]}</a>`), l.text ?? '');
	const c: any = l.image
		? { msgtype: 'm.image', body: l.image.caption ?? l.image.file, filename: l.image.file, url: picture(l.image.file), info: { mimetype: 'image/png', w: l.image.w, h: l.image.h } }
		: { msgtype: 'm.text', body: l.text, ...(html ? { format: 'org.matrix.custom.html', formatted_body: html, 'm.mentions': { user_ids: l.mentions!.map(id) } } : {}) };
	if (relates) c['m.relates_to'] = relates;
	return c;
}
function play(r: Room, lines: Line[], unread: number) {
	const out: Ev[] = [];
	const line = (l: Line, relates?: any) => {
		const ts = at(l.at, l.daysAgo), e = put(r, 'm.room.message', id(l.who), said(l, relates), ts);
		if (l.edited) put(r, 'm.room.message', id(l.who), { msgtype: 'm.text', body: `* ${l.text}`, 'm.new_content': { msgtype: 'm.text', body: l.text }, 'm.relates_to': { rel_type: 'm.replace', event_id: e.event_id } }, ts + 1000);
		for (const [key, who] of Object.entries(l.reactions ?? {})) for (const w of who!) put(r, 'm.reaction', id(w), { 'm.relates_to': { rel_type: 'm.annotation', event_id: e.event_id, key } }, ts + 2000);
		return e;
	};
	for (const l of lines) {
		const e = line(l, l.reply === undefined ? undefined : { 'm.in_reply_to': { event_id: out[l.reply].event_id } });
		out.push(e);
		for (const t of l.thread ?? []) line(t, { rel_type: 'm.thread', event_id: e.event_id, is_falling_back: true, 'm.in_reply_to': { event_id: e.event_id } });
	}
	const read = out[Math.max(0, out.length - 1 - unread)];
	if (read) { r.receipts[read.event_id] = { 'm.read': { [me]: { ts: read.origin_server_ts } } }; r.data['m.fully_read'] = { event_id: read.event_id }; }
	// The others have read to the end.
	const last = out.at(-1);
	if (last) { const seen = ((r.receipts[last.event_id] ??= {})['m.read'] ??= {}); for (const [k, e] of r.state) if (k.startsWith('m.room.member|') && e.state_key !== me && e.state_key !== last.sender) seen[e.state_key!] = { ts: last.origin_server_ts + 5000 }; }
	return out;
}
const old = Date.now() - 90 * 86_400_000, talks: { r: Room; lines: Line[]; unread: number; pinned?: number[] }[] = [];
for (const s of SPACES) {
	const sp = room(`space-${s.key}`);
	start(sp, 'nadia', Object.keys(PEOPLE) as Who[], { name: s.name, topic: s.topic, avatar: s.avatar, type: 'm.space' }, old);
	for (const key of s.rooms) {
		const d = ROOMS.find((r) => r.key === key)!, r = room(key);
		start(r, 'nadia', d.members, d, old);
		put(sp, 'm.space.child', id('nadia'), { via: [SERVER] }, old, r.id);
		put(r, 'm.space.parent', id('nadia'), { via: [SERVER], canonical: true }, old, sp.id);
		if (d.typing) r.typing = [id(d.typing)];
		talks.push({ r, lines: d.lines, unread: d.unread?.count ?? 0, pinned: d.pinned });
	}
}
account['m.direct'] = {};
for (const d of DMS) {
	const r = room(`dm-${d.with}`);
	start(r, d.with, [], {}, old);
	account['m.direct'][id(d.with)] = [r.id];
	talks.push({ r, lines: d.lines, unread: d.unread ?? 0 });
}
const last = (lines: Line[]) => Math.max(...lines.map((l) => at(l.at, l.daysAgo)));
talks.sort((a, b) => last(a.lines) - last(b.lines));
for (const t of talks) { const out = play(t.r, t.lines, t.unread); if (t.pinned) put(t.r, 'm.room.pinned_events', id('nadia'), { pinned: t.pinned.map((i) => out[i].event_id) }, old, ''); }
const cafe = room('cafe'); cafe.invite = true;
put(cafe, 'm.room.create', id(INVITE.from), { room_version: '11' }, old, ''); put(cafe, 'm.room.name', id(INVITE.from), { name: INVITE.name }, old, '');
put(cafe, 'm.room.avatar', id(INVITE.from), { url: picture(`${INVITE.avatar}.png`) }, old, ''); join(cafe, INVITE.from, old); put(cafe, 'm.room.member', id(INVITE.from), { membership: 'invite', ...names.get(me) }, Date.now(), me);

// `DEMO_LONG=1048576`: a chat of that many events over five years, and `DEMO_CHATS=255` others of
// 4,096 each.
const base = (r: Room) => r.long ?? 0, total = (r: Room) => base(r) + r.events.length;
const part = (r: Room, from: number, to: number) => Array.from({ length: Math.max(0, to - from) }, (_, k) => {
	const i = from + k, head = r.head ?? 0;
	return i < head ? strip(r.events[i]) : i < head + base(r) ? past(r.id, base(r), i - head, id, picture) : strip(r.events[i - base(r)]);
});
if (Number(process.env.DEMO_LONG)) {
	const long = (key: string, name: string, count: number) => {
		const r = room(key);
		start(r, 'mira', [], { name }, FROM);
		r.long = count; r.head = r.events.length;
		['Five years of this', 'and all of it is here', 'from the first day'].forEach((body, i) => put(r, 'm.room.message', id('mira'), { msgtype: 'm.text', body }, Date.now() - 60_000 * (3 - i)));
	};
	for (let i = 0; i < Number(process.env.DEMO_CHATS ?? 0); i++) long('year' + String(i).padStart(4, '0'), 'Chat ' + (i + 1), 4096);
	long('fiveyear', 'Five years', Number(process.env.DEMO_LONG));
}

if (process.env.DEMO_EMPTY) { rooms.clear(); account['m.direct'] = {}; }

const strip = ({ at, ...e }: Ev) => e;
const cors = { 'access-control-allow-origin': '*', 'access-control-allow-headers': '*', 'access-control-allow-methods': '*' };
const J = (b: unknown, status = 200) => Response.json(b, { status, headers: cors });
const summary = (r: Room) => { const m = [...r.state.values()].filter((e) => e.type === 'm.room.member'); return { joined_count: m.filter((e) => e.content.membership === 'join').length, invited_count: 0 }; };

function sync(pos: number, body: any) {
	const out: any = {}, receipts: any = {}, typing: any = {}, data: any = {};
	const subs = new Set(Object.keys(body.room_subscriptions ?? {}));
	for (const r of rooms.values()) {
		const fresh = r.made > pos || pos === 0;
		if (!fresh && r.changed <= pos) continue;
		const state = [...r.state.values()].map(strip);
		if (r.invite) { out[r.id] = { initial: fresh, invite_state: state.map(({ type, state_key, sender, content }) => ({ type, state_key, sender, content })), bump_stamp: r.changed, membership: 'invite' }; continue; }
		const limit = subs.has(r.id) ? 30 : 5, news = fresh ? r.events.slice(Math.max(r.head ?? 0, r.events.length - limit)) : r.events.filter((e) => e.at > pos);
		const dm = Object.entries(account['m.direct']).find(([, l]) => (l as string[]).includes(r.id))?.[0], from = r.events.indexOf(news[0]);
		out[r.id] = { initial: fresh, name: r.state.get('m.room.name|')?.content.name, ...(dm ? { is_dm: true, heroes: [{ user_id: dm, ...(({ displayname, avatar_url }) => ({ name: displayname, avatar: avatar_url }))(names.get(dm)) }] } : {}),
			...(fresh ? { required_state: state } : { required_state: news.filter((e) => e.state_key !== undefined).map(strip) }), timeline: news.map(strip), limited: fresh && base(r) + from > 0, prev_batch: `b${base(r) + from}`, num_live: fresh ? 0 : news.length, bump_stamp: r.changed, membership: 'join', ...summary(r) };
		if (Object.keys(r.receipts).length) receipts[r.id] = { type: 'm.receipt', content: r.receipts };
		typing[r.id] = { type: 'm.typing', content: { user_ids: r.typing } };
		if (Object.keys(r.data).length) data[r.id] = Object.entries(r.data).map(([type, content]) => ({ type, content }));
	}
	return { pos: `${clock}`, lists: { all: { count: rooms.size } }, rooms: out, extensions: {
		to_device: { next_batch: '0', events: [] }, e2ee: { device_one_time_keys_count: { signed_curve25519: 50 }, device_unused_fallback_key_types: ['signed_curve25519'], ...(pos === 0 ? {} : { device_lists: { changed: [], left: [] } }) },
		account_data: { global: accountChanged > pos || pos === 0 ? Object.entries(account).map(([type, content]) => ({ type, content })) : [], rooms: data }, receipts: { rooms: receipts }, typing: { rooms: typing } } };
}
let accountChanged = clock;

/** `network.aza.history`: how much there is, each chat's newest part, then the rest of each. */
function history(wanted: { id: string; from?: string }[]) {
	const asked = wanted.map((x) => ({ r: rooms.get(x.id), from: x.from ? Number(x.from.slice(1)) : undefined }));
	const jobs: { room: number; from: number }[] = [], rest: typeof jobs = [];
	asked.forEach(({ r, from }, room) => { if (r) for (let i = from ?? total(r), first = true; i > 0; i -= 256, first = false) (first ? jobs : rest).push({ room, from: i }); });
	jobs.push(...rest);
	const pack = (lines: unknown[]) => new Uint8Array(Bun.zstdCompressSync(lines.map((x) => JSON.stringify(x) + '\n').join(''), { level: 3 }));
	const members = (r: Room) => [...r.state.values()].filter((e) => e.type === 'm.room.member').map(strip);
	let k = 0;
	return new Response(new ReadableStream({
		start: (c) => c.enqueue(pack(asked.map(({ r, from }, room) => (r ? { room, count: from ?? total(r) } : { room, refused: true })))),
		async pull(c) {
			if (k === jobs.length) return c.close();
			c.enqueue(pack(jobs.slice(k, (k += 8)).map(({ room, from }) => {
				const r = asked[room].r!, to = Math.max(0, from - 256);
				return { room, from: `b${from}`, ...(to > 0 ? { next: `b${to}` } : {}), events: part(r, to, from).reverse(), ...(from === (asked[room].from ?? total(r)) ? { members: members(r) } : {}) };
			})));
			await Bun.sleep(Number(process.env.DEMO_PACE ?? 0));
		}
	}), { headers: { ...cors, 'content-type': 'application/zstd' } });
}

let refuse = false, slow = 0;
const options = {
	port: Number(process.argv[2] ?? 8118), idleTimeout: 0,
	async fetch(req: Request): Promise<Response> {
		if (req.method === 'OPTIONS') return new Response(null, { headers: cors });
		const u = new URL(req.url), p = decodeURIComponent(u.pathname), json = () => req.json().catch(() => ({})) as Promise<any>;
		if (p === '/demo/say') {
			const b = await json(), r = [...rooms.values()].find((r) => r.id === `!${b.room}:${SERVER}`);
			if (!r) return J({ error: 'no such room' }, 404);
			if (b.typing !== undefined) { r.typing = b.typing ? [id(b.who)] : []; r.changed = ++clock; changed(); return J({}); }
			if (b.read) { const e = r.events.findLast((e) => e.type === 'm.room.message')!; ((r.receipts[e.event_id] ??= {})['m.read'] ??= {})[id(b.who)] = { ts: Date.now() }; r.changed = ++clock; changed(); return J({}); }
			r.typing = [];
			return J({ event_id: put(r, 'm.room.message', id(b.who), said({ who: b.who, at: '', text: b.text, mentions: b.mentions })).event_id });
		}
		if (p === '/demo/refuse') { refuse = (await json()).on; return J({ refuse }); }
		if (p === '/demo/slow') { slow = (await json()).seconds; setTimeout(() => (slow = 0), 10_000); return J({}); }
		if (p === '/demo/offline') { const { seconds } = await json(); setTimeout(() => { void server.stop(true); setTimeout(() => { server = Bun.serve(options); }, seconds * 1000); }, 50); return J({}); }
		if (p.startsWith('/.well-known')) return J({}, 404);
		const c = p.replace(/^\/_matrix\/(client|media)\/(v1|v3|r0|unstable)/, '');
		if (p.endsWith('/client/versions')) return J({ versions: ['v1.1', 'v1.11', 'v1.12'], unstable_features: { 'org.matrix.simplified_msc3575': true } });
		if (c === '/login') return req.method === 'GET' ? J({ flows: [{ type: 'm.login.password' }] }) : J({ user_id: me, device_id: 'DEMO', access_token: 'demo' });
		if (c === '/account/whoami') return J({ user_id: me, device_id: 'DEMO' });
		if (c.endsWith('/sync')) {
			const body = await json(), pos = Number(u.searchParams.get('pos') ?? 0), until = Date.now() + Number(u.searchParams.get('timeout') ?? 0);
			while (pos > 0 && clock <= pos && Date.now() < until && !req.signal.aborted) await Promise.race([new Promise<void>((r) => wake.push(r)), Bun.sleep(until - Date.now())]);
			return J(sync(pos, body));
		}
		// Keys: kept and handed back, so the device can be this account's first and verified.
		if (c === '/keys/upload') { const b = await json(); if (b.device_keys) keys.devices[b.device_keys.device_id] = b.device_keys; return J({ one_time_key_counts: { signed_curve25519: 50 } }); }
		if (c === '/keys/query') { const b = await json(), mine = me in (b.device_keys ?? {}); return J({ device_keys: mine ? { [me]: keys.devices } : {}, failures: {}, ...(mine && keys.master ? { master_keys: { [me]: keys.master }, self_signing_keys: { [me]: keys.self }, user_signing_keys: { [me]: keys.user } } : {}) }); }
		if (c === '/keys/claim') return J({ one_time_keys: {}, failures: {} });
		if (c === '/keys/device_signing/upload') { const b = await json(); [keys.master, keys.self, keys.user] = [b.master_key, b.self_signing_key, b.user_signing_key]; return J({}); }
		if (c === '/keys/signatures/upload') {
			const b = await json();
			for (const [k, v] of Object.entries<any>(b[me] ?? {})) { const t = keys.devices[k] ?? (keys.master && Object.keys(keys.master.keys)[0].endsWith(k) ? keys.master : undefined); if (t) for (const [w, s] of Object.entries<any>(v.signatures ?? {})) t.signatures = { ...t.signatures, [w]: { ...t.signatures?.[w], ...s } }; }
			return J({ failures: {} });
		}
		if (c.startsWith('/room_keys/version')) { if (req.method === 'POST') { keys.backup = { ...(await json()), version: '1', count: 0, etag: '0' }; return J({ version: '1' }); } return keys.backup ? J(keys.backup) : J({ errcode: 'M_NOT_FOUND', error: 'No backup' }, 404); }
		if (c.startsWith('/room_keys/keys')) return req.method === 'PUT' ? J({ count: 0, etag: '0' }) : J({ rooms: {} });
		// Whole chats at once, as our vmhs streams them.
		if (p === '/_matrix/client/unstable/network.aza.history' && !process.env.DEMO_PLAIN) return history((await json()).rooms);
		if (c === '/user_directory/search') { const { search_term } = await json(); return J({ limited: false, results: [...names].filter(([k, v]) => k !== me && `${k} ${v.displayname}`.toLowerCase().includes(search_term.toLowerCase())).map(([user_id, v]) => ({ user_id, display_name: v.displayname, avatar_url: v.avatar_url })) }); }
		let m = c.match(/^\/profile\/([^/]+)(?:\/(\w+))?/);
		if (m) return names.has(m[1]) ? J(m[2] ? { [m[2]]: names.get(m[1])[m[2]] } : names.get(m[1])) : J({ errcode: 'M_NOT_FOUND', error: 'No such person' }, 404);
		if ((m = c.match(/^\/presence\/([^/]+)/))) return J({ presence: ONLINE.some((w) => id(w) === m![1]) ? 'online' : 'offline' });
		if ((m = c.match(/^\/user\/[^/]+\/account_data\/(.+)$/))) { if (req.method === 'PUT') { account[m[1]] = await json(); accountChanged = ++clock; changed(); return J({}); } return account[m[1]] ? J(account[m[1]]) : J({ errcode: 'M_NOT_FOUND', error: 'none' }, 404); }
		if ((m = c.match(/^\/user\/[^/]+\/rooms\/([^/]+)\/account_data\/(.+)$/))) { const r = rooms.get(m[1])!; r.data[m[2]] = await json(); r.changed = ++clock; changed(); return J({}); }
		if (c === '/media/config' || c === '/config') return J({ 'm.upload.size': 100_000_000 });
		if (c === '/upload') { if (slow) await Bun.sleep(slow * 1000); const key = `up${++n}`; media.set(key, { bytes: new Uint8Array(await req.arrayBuffer()), type: req.headers.get('content-type') ?? 'application/octet-stream' }); return J({ content_uri: `mxc://${SERVER}/${key}` }); }
		if ((m = c.match(/^\/(?:media\/)?(?:download|thumbnail)\/[^/]+\/([^/]+)/))) { const f = media.get(m[1]); return f ? new Response(f.bytes as any, { headers: { ...cors, 'content-type': f.type } }) : J({ errcode: 'M_NOT_FOUND', error: 'No such file' }, 404); }
		if ((m = c.match(/^\/rooms\/([^/]+)\/(.+)$/))) {
			const r = rooms.get(m[1]), rest = m[2];
			if (!r) return J({ errcode: 'M_NOT_FOUND', error: 'No such room' }, 404);
			let k: RegExpMatchArray | null;
			if ((k = rest.match(/^send\/([^/]+)\/(.+)$/))) {
				if (refuse && k[1] === 'm.room.message') return J({ errcode: 'M_FORBIDDEN', error: 'You can’t send messages to this room' }, 403);
				const same = r.events.find((e) => e.unsigned?.transaction_id === k![2]);
				const e = same ?? put(r, k[1], me, await json(), Date.now(), undefined, k[2]);
				r.typing = r.typing.filter((w) => w !== me);
				return J({ event_id: e.event_id });
			}
			if ((k = rest.match(/^redact\/([^/]+)\/(.+)$/))) return J({ event_id: put(r, 'm.room.redaction', me, { redacts: k[1] }, Date.now(), undefined, k[2]).event_id });
			if ((k = rest.match(/^state\/([^/]+)\/?(.*)$/)) && req.method === 'PUT') return J({ event_id: put(r, k[1], me, await json(), Date.now(), k[2]).event_id });
			if (rest === 'members') return J({ chunk: [...r.state.values()].filter((e) => e.type === 'm.room.member').map(strip) });
			if (rest === 'messages') {
				const back = u.searchParams.get('dir') !== 'f', limit = Number(u.searchParams.get('limit') ?? 30), from = u.searchParams.get('from'), all = total(r), i = from ? Number(from.slice(1)) : back ? all : 0;
				const chunk = back ? part(r, Math.max(0, i - limit), i).reverse() : part(r, i, Math.min(all, i + limit)), end = back ? i - limit : i + limit;
				return J({ chunk, start: `b${i}`, ...((back ? end > 0 : end < all) ? { end: `b${end}` } : {}) });
			}
			if ((k = rest.match(/^context\/(.+)$/))) { const i = r.events.findIndex((e) => e.event_id === k![1]); return i < 0 ? J({ errcode: 'M_NOT_FOUND', error: 'none' }, 404) : J({ event: strip(r.events[i]), events_before: r.events.slice(Math.max(0, i - 20), i).reverse().map(strip), events_after: r.events.slice(i + 1, i + 21).map(strip), start: `b${Math.max(0, i - 20)}`, end: `b${i + 21}`, state: [] }); }
			if ((k = rest.match(/^event\/(.+)$/))) { const i = r.long ? numbered(r.id, k[1]) : undefined, e = i === undefined ? r.events.find((e) => e.event_id === k![1]) : { ...past(r.id, r.long!, i, id, picture), at: 0 }; return e ? J(strip(e)) : J({ errcode: 'M_NOT_FOUND', error: 'none' }, 404); }
			if ((k = rest.match(/^relations\/([^/]+)/))) return J({ chunk: r.events.filter((e) => e.content?.['m.relates_to']?.event_id === k![1]).reverse().map(strip) });
			if (rest.startsWith('typing/')) return J({});
			if (rest === 'read_markers' || rest.startsWith('receipt/')) {
				const b = await json(), ev = rest.startsWith('receipt/') ? rest.split('/')[2] : b['m.read'] ?? b['m.read.private'];
				if (b['m.fully_read']) r.data['m.fully_read'] = { event_id: b['m.fully_read'] };
				if (ev) { for (const v of Object.values(r.receipts)) delete v['m.read']?.[me]; ((r.receipts[ev] ??= {})['m.read'] ??= {})[me] = { ts: Date.now() }; }
				r.changed = ++clock; changed(); return J({});
			}
			if (rest === 'leave') { rooms.delete(r.id); changed(); return J({}); }
			if (rest === 'join') { r.invite = false; put(r, 'm.room.member', me, { membership: 'join', ...names.get(me) }, Date.now(), me); return J({ room_id: r.id }); }
		}
		if ((m = c.match(/^\/join\/(.+)$/))) { const r = rooms.get(m[1]); if (r) { r.invite = false; put(r, 'm.room.member', me, { membership: 'join', ...names.get(me) }, Date.now(), me); return J({ room_id: r.id }); } }
		if (c === '/createRoom') { const b = await json(), r = room(`new${++n}`); r.made = ++clock; start(r, ME, [], { name: b.name }, Date.now()); for (const w of b.invite ?? []) { r.state.set(`m.room.member|${w}`, { ...put(r, 'm.room.member', me, { membership: 'join', ...names.get(w) }, Date.now(), w) }); if (b.is_direct) account['m.direct'][w] = [r.id]; } accountChanged = ++clock; changed(); return J({ room_id: r.id }); }
		if (c === '/pushrules/' || c === '/pushrules') return J({ global: { override: [], content: [], room: [], sender: [], underride: [] } });
		if (process.env.DEMO_LOG) console.log('404', req.method, c);
		return J({ errcode: 'M_UNRECOGNIZED', error: 'Not in the demo' }, 404);
	}
};
let server = Bun.serve(options);
console.log(`the demo's homeserver: http://localhost:${server.port}, sign in as ${ME}`);
