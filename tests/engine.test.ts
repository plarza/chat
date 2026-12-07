// The engine as the iPhone runs it, end to end: native (sdk/, not wasm), through the same interface
// Swift calls (sdk/src/ffi.rs), against matrix.aza.network's homeserver (vmhs on azalab-1, by
// tests/homeserver.ts). Two accounts, each on an engine of its own, talk in an encrypted chat.
//
//   bun test tests/engine.test.ts      (needs ssh to azalab-1, and Rust)
//
// sdk/examples/driver.rs is the engine with JSON on stdin and stdout.
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { buildDriver, Engine, removeStores, type Ev } from './engine-driver';
import { applyOps, type RoomsEvent, type TEvent, type TimelineEvent, type TItem } from '../src/lib/protocol.ts';
import { removeHomeservers, startHomeserver } from './homeserver';

const name = `chat-test-engine-${process.pid}`;

let HS = '';
let roomId = '';
let readId = '';
let unreadId = '';
let earlierId = '';
let reactedId = '';
const engines: Engine[] = [];
const PASSWORD = 'bench-password';

beforeAll(async () => {
	const built = buildDriver();
	HS = await startHomeserver(name, { serverName: 'test.local', registrationToken: 'bench' });
	await built;
	process.env.BENCH_HS = HS;
	process.env.BENCH_SERVER_NAME = 'test.local';
	const { account } = await import('../bench/matrix.ts');
	const [ana, ben] = [await account('ana'), await account('ben')];
	roomId = await ana.createRoom({
		name: 'Native',
		invite: [ben.userId],
		initial_state: [{ type: 'm.room.encryption', state_key: '', content: { algorithm: 'm.megolm.v1.aes-sha2' } }]
	});
	await ben.join(roomId);

	// Read to the end, and three after what was read.
	readId = await ana.createRoom({ name: 'Read', invite: [ben.userId] });
	unreadId = await ana.createRoom({ name: 'Unread', invite: [ben.userId] });
	await ben.join(readId);
	await ben.join(unreadId);
	let last = '';
	for (let i = 0; i < 40; i++) last = await ana.send(readId, { msgtype: 'm.text', body: `read ${i}` });
	await ben.receipt(readId, last);
	await ben.receipt(unreadId, await ana.send(unreadId, { msgtype: 'm.text', body: 'seen' }));
	for (let i = 0; i < 3; i++) await ana.send(unreadId, { msgtype: 'm.text', body: `new ${i}` });

	// A room said something in before another, whose newest events are reactions.
	earlierId = await ana.createRoom({ name: 'Earlier', invite: [ben.userId] });
	await ben.join(earlierId);
	await ana.send(earlierId, { msgtype: 'm.text', body: 'said first' });
	reactedId = await ana.createRoom({ name: 'Reacted', invite: [ben.userId] });
	await ben.join(reactedId);
	const said = await ana.send(reactedId, { msgtype: 'm.text', body: 'said second' });
	for (const key of ['😂', '🪵', '⛵', '🤔', '👍', '❤️', '🎉', '👀']) await ana.send(reactedId, { 'm.relates_to': { rel_type: 'm.annotation', event_id: said, key } }, 'm.reaction');
}, 900_000);

afterAll(async () => {
	for (const e of engines) e.stop();
	await removeHomeservers([name]);
	removeStores();
});

test('signs in, syncs the chats, and an encrypted message reaches the other account', async () => {
	const ana = new Engine();
	const ben = new Engine();
	engines.push(ana, ben);
	const who = await ana.signIn(HS, 'ana', PASSWORD);
	expect(who.userId).toBe('@ana:test.local');
	await ben.signIn(HS, 'ben', PASSWORD);
	await ana.until('rooms', '"Native"');
	await ben.until('rooms', '"Native"');

	await ana.run('subscribe', `timeline:${roomId}`);
	await ben.run('subscribe', `timeline:${roomId}`);
	await ben.call('send', { roomId, body: 'Hello from the native engine' });
	const got = await ana.until(`timeline:${roomId}`, 'Hello from the native engine');
	// Decrypted, not "unable to decrypt".
	expect(JSON.stringify(got.data)).toContain('"type":"text"');
	await ben.until(`timeline:${roomId}`, '"state":"sent"');

	// Its Markdown, made HTML by the engine.
	await ben.call('send', { roomId, body: '**Bold** and https://aza.network' });
	const md = await ana.until(`timeline:${roomId}`, 'and https://aza.network');
	expect(JSON.stringify(md.data)).toContain('<strong>Bold</strong> and <a href=\\"https://aza.network\\">https://aza.network</a>');
}, 180_000);

/** The room list's order, as the engine's updates leave it. */
function list(e: Engine) {
	let order: string[] = [];
	for (const ev of e.events.filter((x) => x.ev === 'rooms')) {
		for (const o of (ev.data as { ops?: { op: string; values?: string[]; value?: string; index?: number; length?: number }[] }).ops ?? []) {
			if (o.op === 'reset') order = [...o.values!];
			else if (o.op === 'append') order.push(...o.values!);
			else if (o.op === 'set') order[o.index!] = o.value!;
			else if (o.op === 'insert') order.splice(o.index!, 0, o.value!);
			else if (o.op === 'remove') order.splice(o.index!, 1);
			else if (o.op === 'pushBack') order.push(o.value!);
			else if (o.op === 'pushFront') order.unshift(o.value!);
			else if (o.op === 'popBack') order.pop();
			else if (o.op === 'popFront') order.shift();
			else if (o.op === 'truncate') order.length = o.length!;
			else if (o.op === 'clear') order = [];
		}
	}
	return order;
}

/** A room's summary as the engine last sent it. */
function summary(e: Engine, id: string) {
	for (let i = e.events.length - 1; i >= 0; i--) {
		const ev = e.events[i];
		if (ev.ev !== 'rooms') continue;
		const r = (ev.data as { rooms: { id: string; unread: { messages: number; notifications: number } }[] }).rooms.find((r) => r.id === id);
		if (r) return r;
	}
}

test('signed in afresh, what was read stays read', async () => {
	const ben = new Engine();
	engines.push(ben);
	await ben.signIn(HS, 'ben', PASSWORD);
	await ben.until('rooms', '"Unread"');
	// Long enough for the first sync and the rooms' history to come in behind it.
	await Bun.sleep(8_000);
	expect(summary(ben, readId)?.unread.messages).toBe(0);
	expect(summary(ben, unreadId)?.unread.messages).toBe(3);
	// Its newest events reactions, a room sorts by its message all the same.
	const order = list(ben);
	expect(order.indexOf(reactedId)).toBeGreaterThanOrEqual(0);
	expect(order.indexOf(reactedId)).toBeLessThan(order.indexOf(earlierId));
}, 60_000);

test('a reaction shows on its message at once, and never as a message of its own', async () => {
	const [ana] = engines;
	const ev = await ana.until(`timeline:${roomId}`, 'Hello from the native engine');
	/** The event in a timeline update whose text is `body`. */
	const find = (v: unknown, body: string): { eventId?: string } | undefined => {
		if (!v || typeof v !== 'object') return;
		const o = v as { kind?: string; content?: { body?: string } };
		if (o.kind === 'event' && o.content?.body === body) return o as { eventId?: string };
		for (const x of Object.values(v)) {
			const f = find(x, body);
			if (f) return f;
		}
	};
	const id = find(ev.data, 'Hello from the native engine')?.eventId;
	expect(id).toStartWith('$');
	const from = ana.events.length;
	await ana.call('react', { roomId, itemId: id, key: '👍' });
	/** The message's reactions, as the latest update on the timeline has them. */
	const reactions = () => {
		for (let i = ana.events.length - 1; i >= from; i--) {
			const e = ana.events[i];
			if (e.ev !== `timeline:${roomId}`) continue;
			const found = find(e.data, 'Hello from the native engine') as { reactions?: { key: string; count: number; mine: boolean }[] } | undefined;
			if (found) return found.reactions ?? [];
		}
		return [];
	};
	for (let i = 0; i < 100 && !reactions().some((r) => r.key === '👍'); i++) await Bun.sleep(50);
	expect(reactions()).toContainEqual(expect.objectContaining({ key: '👍', count: 1, mine: true }));
	// The server's copy replaces the one on its way; then everything sent since is looked through.
	await Bun.sleep(3_000);
	expect(reactions()).toContainEqual(expect.objectContaining({ key: '👍', count: 1, mine: true }));
	const since = ana.events.slice(from);
	// Never gone in between (the server answering, before sync brings its copy), never counted twice.
	const seen = since
		.filter((e) => e.ev === `timeline:${roomId}`)
		.map((e) => (find(e.data, 'Hello from the native engine') as { reactions?: { key: string; count: number }[] } | undefined)?.reactions)
		.filter((r) => r !== undefined)
		.map((r) => r!.find((x) => x.key === '👍')?.count ?? 0);
	expect(seen.slice(seen.indexOf(1))).toEqual(seen.slice(seen.indexOf(1)).map(() => 1));

	// Taken back, gone at once and for good; and tapped twice while on its way, there's none.
	const back = ana.events.length;
	await ana.call('react', { roomId, itemId: id, key: '👍' });
	expect(reactions().some((r) => r.key === '👍')).toBe(false);
	await ana.call('react', { roomId, itemId: id, key: '🎉' });
	await ana.call('react', { roomId, itemId: id, key: '🎉' });
	await Bun.sleep(3_000);
	const after = ana.events.slice(back).filter((e) => e.ev === `timeline:${roomId}`).map((e) => (find(e.data, 'Hello from the native engine') as { reactions?: { key: string }[] } | undefined)?.reactions).filter((r) => r !== undefined);
	expect(after.at(-1)!.some((r) => r.key === '👍' || r.key === '🎉')).toBe(false);
	expect(since.filter((e) => e.ev === `timeline:${roomId}` && JSON.stringify(e.data).includes('"type":"unsupported"'))).toEqual([]);
	// Nor is it the chat's latest message.
	const latest = since
		.filter((e) => e.ev === 'rooms')
		.flatMap((e) => (e.data as { rooms: { id: string; latest?: { text: string; isOwn: boolean } }[] }).rooms)
		.filter((r) => r.id === roomId)
		.map((r) => r.latest);
	expect(latest.filter((l) => l?.isOwn && l.text === '')).toEqual([]);
}, 60_000);

/** The event in a timeline update whose text is `body`. */
function itemWith(v: unknown, body: string): { eventId?: string } | undefined {
	if (!v || typeof v !== 'object') return;
	const o = v as { kind?: string; content?: { body?: string } };
	if (o.kind === 'event' && o.content?.body === body) return o as { eventId?: string };
	for (const x of Object.values(v)) {
		const f = itemWith(x, body);
		if (f) return f;
	}
}

test('an edit shows on its message at once, and never as a row of its own', async () => {
	const [ana] = engines;
	await ana.call('send', { roomId, body: 'before the edit' });
	// Its server copy, with an event id to edit.
	let target = '';
	for (let i = 0; i < 100 && !target.startsWith('$'); i++) {
		const last = ana.events.filter((e) => e.ev === `timeline:${roomId}`).map((e) => itemWith(e.data, 'before the edit')?.eventId).filter(Boolean).at(-1);
		target = last ?? '';
		if (!target.startsWith('$')) await Bun.sleep(100);
	}
	expect(target).toStartWith('$');
	const from = ana.events.length;
	await ana.call('edit', { roomId, itemId: target, body: 'after the edit' });
	await ana.until(`timeline:${roomId}`, '"body":"after the edit"', 5_000);
	await Bun.sleep(3_000);
	const since = ana.events.slice(from).filter((e) => e.ev === `timeline:${roomId}`).map((e) => JSON.stringify(e.data));
	// Never "* after the edit" as a message, and once edited, never back to what it said.
	expect(since.some((d) => d.includes('* after the edit'))).toBe(false);
	const first = since.findIndex((d) => d.includes('"body":"after the edit"'));
	expect(first).toBeGreaterThanOrEqual(0);
	expect(since.slice(first).some((d) => d.includes('"body":"before the edit"'))).toBe(false);
}, 60_000);

test("a closed app's notification reads a message whose key came while it was closed", async () => {
	const [ana, ben] = engines;
	await ben.run('close');
	// A chat of its own, so its key is new: sent only once Ben's app had closed.
	const { account } = await import('../bench/matrix.ts');
	const [a, b] = [await account('ana'), await account('ben')];
	const away = await a.createRoom({
		name: 'Away',
		invite: [b.userId],
		initial_state: [{ type: 'm.room.encryption', state_key: '', content: { algorithm: 'm.megolm.v1.aes-sha2' } }]
	});
	await b.join(away);
	await ana.until('rooms', `"id":"${away}"`);
	for (let i = 0; i < 100; i++) {
		try {
			await ana.run('subscribe', `timeline:${away}`);
			break;
		} catch {
			await Bun.sleep(100);
		}
	}
	await ana.call('send', { roomId: away, body: 'While you were away' });
	const sent = await ana.until(`timeline:${away}`, '"state":"sent"');
	const eventId = JSON.stringify(sent.data).match(/"eventId":"(\$[^"]+)"/)?.[1];
	expect(eventId).toBeTruthy();

	// The notification extension: the same store, opened to look, not to sync.
	const look = new Engine();
	engines.push(look);
	try {
		await look.run('open', ben.dir, ben.key, false);
		const n = await look.call('notification', { roomId: away, eventId, catchUp: true });
		expect(n.decrypted).toBe(true);
		expect(n.text).toBe('While you were away');
		expect(n.senderId).toBe('@ana:test.local');
	} finally {
		await look.run('close');
		// The app opens again where it was.
		await ben.run('open', ben.dir, ben.key, true);
	}
	await ben.until('rooms', `"id":"${away}"`);
	await ben.run('subscribe', `timeline:${away}`);
	await ben.until(`timeline:${away}`, 'While you were away');
}, 120_000);

test('a file goes up encrypted, and the other account downloads and decrypts it', async () => {
	const [ana, ben] = engines;
	// Opened again by the test before: watching its chat again.
	await ben.until('rooms', `"id":"${roomId}"`);
	await ben.run('subscribe', `timeline:${roomId}`);
	const bytes = new TextEncoder().encode('the native engine uploads this');
	await ana.run('sendAttachment', { roomId, localId: 'up1', filename: 'note.txt', mimetype: 'text/plain', kind: 'file' }, Buffer.from(bytes).toString('hex'));
	await ana.until('upload:up1', `"total":${bytes.length}`);
	const ev = await ben.until(`timeline:${roomId}`, '"filename":"note.txt"');
	const source = JSON.stringify(ev.data).match(/"source":"((?:[^"\\]|\\.)*)"/)?.[1];
	expect(source).toBeTruthy();
	const media = await ben.run('media', JSON.parse(`"${source}"`));
	expect(media.bytes).toBe(bytes.length);
}, 120_000);

/** The room list as the iPhone app keeps it (Rooms.apply): the order it had, with each event since put on it. */
function roomOrder(events: Ev[], from: string[] = []) {
	let order = from.slice();
	for (const e of events.filter((x) => x.ev === 'rooms')) {
		const ev = e.data as RoomsEvent;
		order = ev.kind === 'snapshot' ? ev.order.slice() : applyOps(order, ev.ops);
	}
	return order;
}

test('reopened, the store shows the chats before the network answers, each once', async () => {
	const ana = engines[0];
	const held = roomOrder(ana.events);
	expect(held).toContain(roomId);
	await ana.run('close');
	// Closed, it holds nothing of the store open: iOS kills an app that's suspended holding a lock
	// on a file it shares, and the app closes the engine when it goes to the background.
	const open = (await Bun.$`lsof -p ${ana.pid}`.nothrow().text()).split('\n').filter((l) => l.includes(ana.dir));
	expect(open).toEqual([]);
	ana.events.length = 0;
	const t = performance.now();
	await ana.run('open', ana.dir, ana.key, true);
	const first = await ana.until('rooms', '"Native"', 5_000);
	expect(performance.now() - t).toBeLessThan(2_000);
	// From the store: the first the engine sent, before sync's first answer.
	expect(ana.events.find((e) => e.ev === 'rooms')).toBe(first);
	// The app still has the list from before it closed: the new one replaces it, not adds to it.
	await ana.until('rooms', '"loaded":true', 30_000);
	const order = roomOrder(ana.events, held);
	expect(order.length).toBeGreaterThan(0);
	expect(new Set(order).size).toBe(order.length);
	expect(order).toEqual(held);
}, 30_000);

/** The homeserver as a phone reaches it: every request `ms` later, each way. */
function slowLink(ms: number) {
	const server = Bun.serve({
		port: 0,
		idleTimeout: 0,
		async fetch(req) {
			const url = new URL(req.url);
			await Bun.sleep(ms);
			const headers = new Headers(req.headers);
			headers.delete('host');
			const res = await fetch(`${HS}${url.pathname}${url.search}`, { method: req.method, headers, body: req.body ? await req.arrayBuffer() : undefined, decompress: false });
			const body = await res.arrayBuffer();
			await Bun.sleep(ms);
			return new Response(body, { status: res.status, headers: res.headers });
		}
	});
	return { url: `http://localhost:${server.port}`, stop: () => server.stop(true) };
}

/** Whether my reaction with `key` is on the message `id`, after each of the timeline's updates from the `from`th event on. */
function mineAfterEach(e: Engine, id: string, key: string, from: number) {
	let items: TItem[] = [];
	const out: boolean[] = [];
	e.events.forEach((ev, n) => {
		if (ev.ev !== `timeline:${roomId}`) return;
		const t = ev.data as TimelineEvent;
		if (t.kind === 'snapshot') items = t.items.slice();
		else if (t.kind === 'diff') items = applyOps(items, t.ops);
		else return;
		if (n < from) return;
		const m = items.find((i): i is TEvent => i.kind === 'event' && i.eventId === id);
		out.push(m?.reactions.find((r) => r.key === key)?.mine ?? false);
	});
	return out;
}

test('over a slow link, a reaction shows at once and stays, and taken back, stays gone', async () => {
	const link = slowLink(400);
	const ana = new Engine();
	engines.push(ana);
	try {
		await ana.signIn(link.url, 'ana', PASSWORD);
		await ana.until('rooms', '"Native"');
		await ana.run('subscribe', `timeline:${roomId}`);
		await ana.call('send', { roomId, body: 'react to this' });
		await ana.until(`timeline:${roomId}`, '"state":"sent"');
		const target = await ana.call('searchMessages', { term: 'react to this', limit: 1 }).then((h: { eventId: string }[]) => h[0]?.eventId);
		expect(target).toBeTruthy();

		// Added: there in the next update, and in every one after, through the send and sync's copy.
		let from = ana.events.length;
		const t = performance.now();
		await ana.call('react', { roomId, itemId: target, key: '🪵' });
		await ana.until(`timeline:${roomId}`, '"🪵"');
		expect(performance.now() - t).toBeLessThan(300);
		await Bun.sleep(6_000);
		const added = mineAfterEach(ana, target, '🪵', from);
		expect(added[0]).toBe(true);
		expect(added).not.toContain(false);

		// Taken back: gone at once, and not back.
		from = ana.events.length;
		await ana.call('react', { roomId, itemId: target, key: '🪵' });
		await Bun.sleep(6_000);
		const removed = mineAfterEach(ana, target, '🪵', from);
		expect(removed.length).toBeGreaterThan(0);
		expect(removed).not.toContain(true);
	} finally {
		link.stop();
	}
}, 120_000);
