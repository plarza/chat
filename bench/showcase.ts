// Seeds a fresh homeserver with the demo's world (src/lib/demo/data.ts): its people, three spaces,
// their rooms and conversations, DMs and an invite, for screenshots of the apps against a real server.
// Messages are sent as an application service, the only way to give them their own timestamps.
//
//   docker run -d --name chat-showcase -p 8028:8028 -v chat-showcase-db:/var/lib/tuwunel \
//     -e TUWUNEL_PORT=8028 -e TUWUNEL_ADDRESS=0.0.0.0 -e TUWUNEL_SERVER_NAME=example.org \
//     -e TUWUNEL_ALLOW_REGISTRATION=true -e TUWUNEL_REGISTRATION_TOKEN=showcase \
//     -e TUWUNEL_ALLOW_FEDERATION=false -e 'TUWUNEL_TRUSTED_SERVERS=[]' ghcr.io/matrix-construct/tuwunel:latest
//   BENCH_HS=http://localhost:8028 BENCH_SERVER_NAME=example.org BENCH_REGISTRATION_TOKEN=showcase bun showcase.ts
//
// Then sign in as `jules` with the password in matrix.ts.
import { readFileSync } from 'node:fs';
import { DMS, INVITE, ME, ONLINE, PEOPLE, ROOMS, SPACES, type Line, type Who } from '../src/lib/demo/data.ts';
import { account, Client, HS, SERVER } from './matrix.ts';

const img = new URL('../src/lib/demo/img/', import.meta.url).pathname;
const AS_TOKEN = 'showcase-as-token';
const id = (w: Who) => `@${w}:${SERVER}`;
const esc = (s: string) => s.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');

function at(hm: string, daysAgo = 0) {
	const [h, m] = hm.split(':').map(Number);
	const d = new Date();
	d.setDate(d.getDate() - daysAgo);
	d.setHours(h, m, 0, 0);
	return d.getTime();
}

/** Acts as any user, at any time. */
class As extends Client {
	constructor() {
		super(`@showcase:${SERVER}`, AS_TOKEN);
	}
	as<T = any>(who: Who, method: string, path: string, body?: unknown, ts?: number, raw?: { data: Uint8Array; type: string }): Promise<T> {
		const q = `user_id=${encodeURIComponent(id(who))}${ts ? `&ts=${ts}` : ''}`;
		return this.call<T>(method, `${path}${path.includes('?') ? '&' : '?'}${q}`, body, raw);
	}
	private n = 0;
	send(room: string, content: unknown, type = 'm.room.message', who?: Who, ts?: number): Promise<string> {
		return this.as<{ event_id: string }>(who!, 'PUT', `/_matrix/client/v3/rooms/${encodeURIComponent(room)}/send/${type}/s${Date.now()}-${this.n++}`, content, ts).then((r) => r.event_id);
	}
	stateAs(who: Who, room: string, type: string, key: string, content: unknown, ts?: number) {
		return this.as(who, 'PUT', `/_matrix/client/v3/rooms/${encodeURIComponent(room)}/state/${type}/${encodeURIComponent(key)}`, content, ts);
	}
	createAs(who: Who, opts: Record<string, unknown>): Promise<string> {
		return this.as<{ room_id: string }>(who, 'POST', '/_matrix/client/v3/createRoom', opts).then((r) => r.room_id);
	}
	joinAs(who: Who, room: string) {
		return this.as(who, 'POST', `/_matrix/client/v3/join/${encodeURIComponent(room)}`, {});
	}
}

// 1. An admin (the first account) registers the appservice in the admin room.
const admin = await account('admin');
const rooms = await admin.call<{ joined_rooms: string[] }>('GET', '/_matrix/client/v3/joined_rooms');
const adminRoom = rooms.joined_rooms[0];
const registration = `id: showcase
url: null
as_token: ${AS_TOKEN}
hs_token: showcase-hs-token
sender_localpart: showcase
rate_limited: false
namespaces:
  users:
    - exclusive: false
      regex: '@.*:${esc(SERVER)}'`;
await admin.send(adminRoom, { msgtype: 'm.text', body: `!admin appservices register\n\`\`\`yaml\n${registration}\n\`\`\`` });
const asc = new As();
for (let i = 0; ; i++) {
	try {
		await asc.call('GET', '/_matrix/client/v3/account/whoami');
		break;
	} catch (e) {
		if (i > 40) throw e;
		await new Promise((r) => setTimeout(r, 250));
	}
}

// 2. People: `jules` with a password to sign in with, the rest through the appservice.
const people = Object.keys(PEOPLE) as Who[];
await account(ME);
for (const w of people.filter((w) => w !== ME)) {
	await asc.call('POST', '/_matrix/client/v3/register', { type: 'm.login.application_service', username: w }).catch((e) => {
		if (!String(e).includes('M_USER_IN_USE')) throw e;
	});
}
const uploads = new Map<string, string>();
async function upload(file: string) {
	if (!uploads.has(file)) uploads.set(file, await asc.upload(readFileSync(img + file), 'image/png'));
	return uploads.get(file)!;
}
for (const w of people) {
	const avatar = await upload(`${w}.png`);
	await asc.as(w, 'PUT', `/_matrix/client/v3/profile/${encodeURIComponent(id(w))}/displayname`, { displayname: PEOPLE[w] });
	await asc.as(w, 'PUT', `/_matrix/client/v3/profile/${encodeURIComponent(id(w))}/avatar_url`, { avatar_url: avatar });
}

// 3. Spaces and their rooms, made by nadia, joined by their members.
const owner: Who = 'nadia';
const roomIds = new Map<string, string>();
const lastRead = new Map<string, string>();
const direct: Record<string, string[]> = {};
const conversations: { name: string; room: string; lines: Line[]; unread: number; after?: (events: string[]) => Promise<void> }[] = [];

async function create(name: string, topic: string | undefined, avatar: string | undefined, extra: Record<string, unknown> = {}) {
	const initial_state = avatar ? [{ type: 'm.room.avatar', state_key: '', content: { url: await upload(`${avatar}.png`) } }] : [];
	return asc.createAs(owner, { preset: 'public_chat', name, topic, initial_state, ...extra });
}

/** Sends a room's lines in order: replies, threads, reactions, mentions, pictures, edits. */
async function play(room: string, lines: Line[], unread = 0) {
	const events: string[] = [];
	async function line(l: Line, thread?: { root: string; last: string }) {
		const ts = at(l.at, l.daysAgo);
		let content: Record<string, unknown>;
		if (l.image) {
			content = { msgtype: 'm.image', body: l.image.caption ?? l.image.file, filename: l.image.file, url: await upload(l.image.file), info: { mimetype: 'image/png', w: l.image.w, h: l.image.h, size: readFileSync(img + l.image.file).length } };
		} else {
			content = { msgtype: 'm.text', body: l.text };
			if (l.mentions?.length) {
				let html = l.text!;
				for (const w of l.mentions) html = html.replaceAll(`@${PEOPLE[w]}`, `<a href="https://matrix.to/#/${id(w)}">${PEOPLE[w]}</a>`);
				content.format = 'org.matrix.custom.html';
				content.formatted_body = html;
				content['m.mentions'] = { user_ids: l.mentions.map(id) };
			}
		}
		if (thread) content['m.relates_to'] = { rel_type: 'm.thread', event_id: thread.root, is_falling_back: true, 'm.in_reply_to': { event_id: thread.last } };
		else if (l.reply !== undefined) content['m.relates_to'] = { 'm.in_reply_to': { event_id: events[l.reply] } };
		const ev = await asc.send(room, content, 'm.room.message', l.who, ts);
		if (l.edited) await asc.send(room, { msgtype: 'm.text', body: `* ${l.text}`, 'm.new_content': { msgtype: 'm.text', body: l.text }, 'm.relates_to': { rel_type: 'm.replace', event_id: ev } }, 'm.room.message', l.who, ts + 40_000);
		let n = 0;
		for (const [key, who] of Object.entries(l.reactions ?? {}))
			for (const w of who!) await asc.send(room, { 'm.relates_to': { rel_type: 'm.annotation', event_id: ev, key } }, 'm.reaction', w, ts + 20_000 + n++ * 7_000);
		return ev;
	}
	for (const l of lines) {
		const ev = await line(l);
		events.push(ev);
		let last = ev;
		for (const t of l.thread ?? []) last = await line(t, { root: ev, last });
	}
	// Read up to where the unread ones start.
	const read = events[Math.max(0, events.length - 1 - unread)];
	if (read) lastRead.set(room, read);
	return events;
}

for (const s of SPACES) {
	const space = await create(s.name, s.topic, s.avatar, { creation_content: { type: 'm.space' } });
	for (const w of people) if (w !== owner) await asc.joinAs(w, space);
	for (const key of s.rooms) {
		const r = ROOMS.find((r) => r.key === key)!;
		const room = await create(r.name, r.topic, r.avatar);
		roomIds.set(key, room);
		await asc.stateAs(owner, space, 'm.space.child', room, { via: [SERVER], suggested: true });
		await asc.stateAs(owner, room, 'm.space.parent', space, { via: [SERVER], canonical: true });
		for (const w of r.members) if (w !== owner) await asc.joinAs(w, room);
		if (!r.members.includes(ME)) await asc.joinAs(ME, room);
		if (r.muted)
			await asc.as(ME, 'PUT', `/_matrix/client/v3/pushrules/global/override/${encodeURIComponent(room)}`, { conditions: [{ kind: 'event_match', key: 'room_id', pattern: room }], actions: [] });
		conversations.push({ name: `#${r.name}`, room, lines: r.lines, unread: r.unread?.count ?? 0, after: async (events) => {
			if (r.pinned) await asc.stateAs(owner, room, 'm.room.pinned_events', '', { pinned: r.pinned.map((i) => events[i]) });
		} });
	}
}

// 4. DMs, each started by the other person.
for (const d of DMS) {
	const room = await asc.createAs(d.with, { preset: 'trusted_private_chat', is_direct: true, invite: [id(ME)] });
	await asc.joinAs(ME, room);
	direct[id(d.with)] = [room];
	conversations.push({ name: `DM with ${PEOPLE[d.with]}`, room, lines: d.lines, unread: d.unread ?? 0 });
}
await asc.as(ME, 'PUT', `/_matrix/client/v3/user/${encodeURIComponent(id(ME))}/account_data/m.direct`, direct);

// 5. The conversations, the one with the oldest last message first: the server orders the list by
// when a room last changed, not by the messages' own times.
const latest = (lines: Line[]): number => Math.max(...lines.map((l) => Math.max(at(l.at, l.daysAgo), latest(l.thread ?? []))), 0);
conversations.sort((a, b) => latest(a.lines) - latest(b.lines));
for (const c of conversations) {
	const events = await play(c.room, c.lines, c.unread);
	await c.after?.(events);
	console.log(`${c.name}: ${events.length} messages`);
}
for (const r of ROOMS.filter((r) => r.typing))
	await asc.as(r.typing!, 'PUT', `/_matrix/client/v3/rooms/${encodeURIComponent(roomIds.get(r.key)!)}/typing/${encodeURIComponent(id(r.typing!))}`, { typing: true, timeout: 3_600_000 });

// 6. An invite still waiting, read receipts, and who's online.
const cafe = await asc.createAs(INVITE.from, {
	preset: 'private_chat',
	name: INVITE.name,
	topic: INVITE.topic,
	initial_state: [{ type: 'm.room.avatar', state_key: '', content: { url: await upload(`${INVITE.avatar}.png`) } }]
});
await asc.as(INVITE.from, 'POST', `/_matrix/client/v3/rooms/${encodeURIComponent(cafe)}/invite`, { user_id: id(ME) });
// Read as a client reads: the receipt and the fully-read marker together (the marker is where a
// chat's "new" line goes).
for (const [room, ev] of lastRead) await asc.as(ME, 'POST', `/_matrix/client/v3/rooms/${encodeURIComponent(room)}/read_markers`, { 'm.fully_read': ev, 'm.read': ev });
for (const w of ONLINE) await asc.as(w, 'PUT', `/_matrix/client/v3/presence/${encodeURIComponent(id(w))}/status`, { presence: 'online' }).catch(() => {});
console.log(`seeded ${HS}: sign in as ${ME}`);
