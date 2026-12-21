// The engine as the iPhone runs it, end to end: native (sdk/, not wasm), through the same interface
// Swift calls (sdk/src/ffi.rs), against matrix.aza.network's homeserver (vmhs on azalab-1, by
// tests/homeserver.ts). Two accounts, each on an engine of its own, talk in an encrypted chat.
//
//   bun test tests/engine.test.ts      (needs ssh to azalab-1, and Rust)
//
// sdk/examples/driver.rs is the engine with JSON on stdin and stdout.
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { buildDriver, Engine, proxyLink, removeStores, type Ev } from './engine-driver';
import { applyOps, applyTimeline, type RoomsEvent, type TEvent, type TimelineEvent, type TimelineState, type TItem } from '../src/lib/protocol.ts';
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
	readId = await ana.createRoom({ name: 'Read', invite: [ben.userId], initial_state: [
		{ type: 'im.ponies.room_emotes', state_key: 'test-pack', content: { images: { wave: { url: 'mxc://test.local/wave' } } } },
		{ type: 'm.bridge', state_key: 'test-bridge', content: { protocol: { id: 'test' } } }
	] });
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

test('an encrypted sticker quotes the selected message on the other device', async () => {
	const [ana, ben] = engines;
	const topic = `timeline:${roomId}`;
	const received = await ana.until(topic, 'Hello from the native engine');
	const replyTo = itemWith(received.data, 'Hello from the native engine')?.eventId;
	expect(replyTo).toStartWith('$');
	const request = { roomId, transactionId: crypto.randomUUID(), body: 'wave sticker', url: 'mxc://test.local/wave', replyTo };
	expect(await ana.call('sendSticker', request)).toBe(request.transactionId);
	expect(await ana.call('sendSticker', request)).toBe(request.transactionId);
	await ben.until(topic, 'wave sticker');
	const sticker = timelineOf(ben, topic).items.find((i) =>
		i.kind === 'event' && i.content.type === 'media' && i.content.filename === 'wave sticker');
	expect(sticker).toMatchObject({ content: { kind: 'sticker' }, replyTo: { eventId: replyTo } });
}, 32_768);

test('sync supplies room emoji and bridge state to both clients without a full state request', async () => {
	const [, ben] = engines;
	await ben.until('rooms', '"Read"');
	const packs = await ben.call('roomState', { roomId: readId, type: 'im.ponies.room_emotes' });
	expect(packs).toMatchObject([{ state_key: 'test-pack', content: { images: { wave: { url: 'mxc://test.local/wave' } } } }]);
	expect(await ben.call('isBridged', readId)).toBe(true);
	expect(await ben.call('isBridged', roomId)).toBe(false);
}, 30_000);

/** A room's summary as the engine last sent it. */
function summary(e: Engine, id: string) {
	for (let i = e.events.length - 1; i >= 0; i--) {
		const ev = e.events[i];
		if (ev.ev !== 'rooms') continue;
		const r = (ev.data as { rooms: { id: string; unread: { messages: number; notifications: number } }[] }).rooms.find((r) => r.id === id);
		if (r) return r;
	}
}

/** What a room's summary last said was said there, and whether it's still going out. */
function latest(e: Engine, id: string, events: Ev[] = e.events) {
	for (let i = events.length - 1; i >= 0; i--) {
		const ev = events[i];
		if (ev.ev !== 'rooms') continue;
		const r = (ev.data as { rooms: { id: string; latest?: { text?: string; sending?: boolean } | null }[] }).rooms.find((r) => r.id === id);
		if (r) return r.latest ?? undefined;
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
	const order = roomOrder(ben.events);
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
	const start = ana.events.length;
	const bytes = new TextEncoder().encode('the native engine uploads this');
	await ana.run('sendAttachment', { roomId, localId: 'up1', filename: 'note.txt', mimetype: 'text/plain', kind: 'file' }, Buffer.from(bytes).toString('hex'));
	await ana.until('upload:up1', `"total":${bytes.length}`);
	const ev = await ben.until(`timeline:${roomId}`, '"filename":"note.txt"');
	// Progress is one versioned set, even in an encrypted chat. Replaying the whole
	// stream must still produce a complete view, including when sync beats the response.
	const progress = ana.events.slice(start).find((e) =>
		e.ev === `timeline:${roomId}` && JSON.stringify(e.data).includes(`"current":${bytes.length}`)
	);
	expect(progress?.data).toMatchObject({ kind: 'diff', ops: [{ op: 'set' }] });
	expect(timelineOf(ana, `timeline:${roomId}`).items.some((item) =>
		item.kind === 'event' && item.content.type === 'media' && item.content.filename === 'note.txt'
	)).toBe(true);
	const source = JSON.stringify(ev.data).match(/"source":"((?:[^"\\]|\\.)*)"/)?.[1];
	expect(source).toBeTruthy();
	const media = await ben.run('media', JSON.parse(`"${source}"`));
	expect(media.bytes).toBe(bytes.length);
	// Back through sync, so nothing of this test is still going out when the next begins.
	await ana.when(() => (latest(ana, roomId)?.text === 'note.txt' && !latest(ana, roomId)?.sending ? true : undefined), 'note.txt sent and back');
}, 120_000);

test('a GIF picked as animated WebP goes out as a moving picture', async () => {
	const [ana, ben] = engines;
	const bytes = await Bun.file(new URL('./loop.webp', import.meta.url)).bytes();
	await ana.run('sendAttachment', { roomId, localId: 'gif1', filename: 'Loop.webp', mimetype: 'image/webp', kind: 'image', width: 64, height: 48, animated: true }, Buffer.from(bytes).toString('hex'));
	const ev = await ben.until(`timeline:${roomId}`, '"filename":"Loop.webp"');
	const item = timelineOf(ben, `timeline:${roomId}`).items.find((i) => i.kind === 'event' && i.content.type === 'media' && i.content.filename === 'Loop.webp');
	expect(item?.kind === 'event' && item.content.type === 'media' && item.content.media.animated).toBe(true);
	expect(ev).toBeTruthy();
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

/** Closes `e` and opens it again on its store; answers the first room list it sends, and how soon. */
async function reopen(e: Engine) {
	await e.run('close');
	// Closed, it holds nothing of the store open: iOS kills an app that's suspended holding a lock
	// on a file it shares, and the app closes the engine when it goes to the background.
	const open = (await Bun.$`lsof -p ${e.pid}`.nothrow().text()).split('\n').filter((l) => l.includes(e.dir));
	expect(open).toEqual([]);
	const before = e.events.length;
	const t = performance.now();
	await e.run('open', e.dir, e.key, true);
	const first = await e.when(() => e.events.slice(before).find((x) => x.ev === 'rooms'), 'a room list', 5_000);
	return { first, ms: performance.now() - t, since: before };
}

test('reopened, the chats show from the store before the network answers, as they were, each once', async () => {
	// A device of its own, which says nothing: nothing of its own is on its way when it closes.
	const ben = new Engine();
	engines.push(ben);
	await ben.signIn(HS, 'ben', PASSWORD);
	await ben.until('rooms', '"loaded":true');
	await ben.until('rooms', '"Native"');
	const { first, ms, since } = await reopen(ben);
	// The list as the engine last showed it before it closed.
	const held = roomOrder(ben.events.slice(0, since));
	expect(held).toContain(roomId);
	expect(ms).toBeLessThan(2_000);
	// From the store, before sync's first answer: the same chats in the same order.
	expect(roomOrder([first])).toEqual(held);
	// Sync's answers change that list, never add a second of any chat to it.
	await ben.when(() => (ben.events.slice(since).some((x) => x.ev === 'rooms' && JSON.stringify(x.data).includes('"loaded":true')) ? true : undefined), 'loaded again', 30_000);
	const order = roomOrder(ben.events.slice(since));
	expect(new Set(order).size).toBe(order.length);
	expect(new Set(order)).toEqual(new Set(held));
	ben.stop();
}, 120_000);

test('a message sent just before the app closes is there when it opens again, its chat first, from the store', async () => {
	const ana = engines[0];
	const body = 'Said as it closed';
	await ana.call('send', { roomId, body });
	// The server has it: sent, or back through sync already.
	await ana.when(() => (ana.events.some((x) => x.ev.startsWith(`timeline:${roomId}`) && JSON.stringify(x.data).includes(body) && JSON.stringify(x.data).includes('"state":"sent"')) || (latest(ana, roomId)?.text === body && !latest(ana, roomId)?.sending) ? true : undefined), 'sent');
	const { first } = await reopen(ana);
	// From the store alone, before any network: still there, its chat still first.
	expect(roomOrder([first])[0]).toBe(roomId);
	expect(latest(ana, roomId, [first])?.text).toBe(body);
	// And once sync brings the server's copy, there once.
	await ana.when(() => (latest(ana, roomId)?.text === body && !latest(ana, roomId)?.sending ? true : undefined), 'back through sync', 30_000);
	await ana.run('subscribe', `timeline:${roomId}`);
	await ana.call('timelineSnapshot', { topic: `timeline:${roomId}` });
	const snap = await ana.when(() => [...ana.events].reverse().find((x) => x.ev === `timeline:${roomId}` && (x.data as TimelineEvent).kind === 'snapshot'), 'a timeline');
	expect(JSON.stringify(snap.data).split(body).length - 1).toBe(1);
}, 120_000);

test('a long chat comes back whole and in order, its newest last, across the hole a sync skipped', async () => {
	const { account } = await import('../bench/matrix.ts');
	const [ana, ben] = [await account('ana'), await account('ben')];
	const long = await ana.createRoom({ name: 'Long', invite: [ben.userId] });
	await ben.join(long);
	const sent: string[] = [];
	const say = async (body: string) => {
		sent.push(body);
		await ana.send(long, { msgtype: 'm.text', body });
	};
	for (let i = 0; i < 60; i++) await say(`before ${i}`);
	const e = new Engine();
	engines.push(e);
	await e.signIn(HS, 'ben', PASSWORD);
	await e.until('rooms', 'before 59', 60_000);
	await e.run('close');
	// While it's closed, more than a sync's timeline brings: its next sync skips ahead, leaving a hole.
	for (let i = 0; i < 150; i++) await say(`after ${i}`);
	e.events.length = 0;
	await e.run('open', e.dir, e.key, true);
	const topic = `timeline:${long}`;
	await e.run('subscribe', topic);
	await e.until(topic, 'after 149', 60_000);
	// The newest first: what opens is the latest of the chat, never an older run.
	const opened = said(timelineOf(e, topic), /^(before|after) /);
	expect(opened.at(-1)).toBe('after 149');
	expect(opened).toEqual(sent.slice(sent.length - opened.length));
	// Back to the start, a page at a time, as scrolling does (the history reader reads it in too).
	for (let n = 0; n < 60; n++) if (await e.call('paginate', { roomId: long, count: 40 })) break;
	expect(said(timelineOf(e, topic), /^(before|after) /)).toEqual(sent);

	// A second subscriber (the same chat opened again before the first let go) gets the whole list,
	// as a newer version, and diffs go on from it.
	const was = timelineOf(e, topic).v;
	await e.call('timelineSnapshot', { topic });
	const again = timelineOf(e, topic);
	expect(again.v).toBeGreaterThan(was);
	await say('last');
	await e.until(topic, '"last"', 30_000);
	expect(said(timelineOf(e, topic), /^(before |after |last)/)).toEqual(sent);
}, 900_000);

test('new messages unlock scrolling when the beginning of a chat leaves the window', async () => {
	const { account } = await import('../bench/matrix.ts');
	const sender = await account('scroll');
	const roomId = await sender.createRoom({ name: 'Scroll' });
	const topic = `timeline:${roomId}`;
	const say = (body: string) => sender.send(roomId, { msgtype: 'm.text', body });
	await say('first');
	const e = new Engine();
	engines.push(e);
	await e.signIn(HS, 'scroll', PASSWORD);
	await e.until('rooms', '"first"');
	await e.run('subscribe', topic);
	const beginning = async (count: number) => {
		let start = false;
		for (let i = 0; i < 4 && !start; i++) start = await e.call('paginate', { roomId, count });
		expect(start).toBe(true);
		const state = timelineOf(e, topic);
		expect(state.pagination).toBe('start');
		expect(state.items[0]?.kind).toBe('start');
		expect(said(state, /./)[0]).toBe('first');
	};
	await beginning(10);
	const since = e.events.length;
	for (let i = 1; i <= 90; i++) await say(`live ${i}`);
	await e.until(topic, '"live 90"');
	const tail = timelineOf(e, topic);
	expect(said(tail, /./)).not.toContain('first');
	expect(tail.items.some((i) => i.kind === 'start')).toBe(false);
	expect(tail.pagination).toBe('idle');
	expect(e.events.slice(since).filter((x) => x.ev === topic).map((x) => x.data)).toContainEqual({ kind: 'pagination', state: 'idle' });
	await beginning(100);
}, 60_000);

test('leaving a search result cancels its pending window, even when reopened', async () => {
	const requested = Promise.withResolvers<void>();
	const resume = Promise.withResolvers<void>();
	let calls = 0;
	const link = proxyLink(HS, 0, async (url) => {
		if (!url.pathname.includes('/context/')) return;
		const stale = ++calls === 1;
		if (stale) {
			requested.resolve();
			await resume.promise;
		}
		return Response.json({ event: message('hit'), events_after: stale ? [] : [message('new')] });
	});
	const e = new Engine();
	engines.push(e);
	try {
		await e.signIn(link.url, 'ana', PASSWORD);
		await e.until('rooms', '"Read"');
		const topic = `timeline:${readId}|at:$hit`;
		const first = e.run('subscribe', topic);
		await requested.promise;
		await e.run('unsubscribe', topic);
		await e.run('subscribe', topic);
		resume.resolve();
		await first;
		expect(said(timelineOf(e, topic), /./)).toEqual(['hit', 'new']);
	} finally {
		resume.resolve();
		link.stop();
	}
}, 60_000);

function message(body: string) {
	return { type: 'm.room.message', event_id: '$' + body, sender: '@ana:test.local', origin_server_ts: 1, content: { msgtype: 'm.text', body } };
}

test('thread replies follow the server across pages, even when clocks disagree', async () => {
	const { account } = await import('../bench/matrix.ts');
	const ana = await account('ana');
	const roomId = await ana.createRoom({ name: 'Long thread' });
	const threadRoot = await ana.send(roomId, { msgtype: 'm.text', body: 'root' });
	await ana.state(roomId, 'm.room.pinned_events', '', { pinned: [threadRoot] });
	const reply = (body: string) => ana.send(roomId, { msgtype: 'm.text', body, 'm.relates_to': { rel_type: 'm.thread', event_id: threadRoot } });
	for (let i = 1; i <= 55; i++) await reply(`reply ${i}`);
	const expected: string[] = [];
	let rootRequests = 0;
	const link = proxyLink(HS, 0, async (url) => {
		if (decodeURIComponent(url.pathname).endsWith('/event/' + threadRoot)) rootRequests++;
		// Keep the root out of local history. The thread must fetch it separately.
		if (url.pathname.endsWith('/messages')) return Response.json({ chunk: [] });
		if (!url.pathname.endsWith('/m.thread')) return;
		const page = await ana.call<{ chunk: { content: { body: string }; origin_server_ts: number }[] }>('GET', url.pathname + url.search);
		for (const event of page.chunk) {
			expected.unshift(event.content.body);
			event.origin_server_ts = expected.length % 3;
		}
		return Response.json(page);
	});
	const e = new Engine();
	engines.push(e);
	try {
		await e.signIn(link.url, 'ana', PASSWORD);
		await e.until('rooms', '"Long thread"');
		const topic = `timeline:${roomId}|${threadRoot}`;
		await e.run('subscribe', topic);
		await e.until(topic, '"reply 20"');
		expect(rootRequests).toBe(1);
		for (let n = 0; n < 5; n++) if (await e.call('paginate', { roomId, threadRoot })) break;
		expect(expected).toHaveLength(55);
		expect(said(timelineOf(e, topic), /./)).toEqual(['root', ...expected]);
		const pins = `timeline:${roomId}|pinned`;
		await e.run('subscribe', pins);
		await reply('live reply');
		await e.until(topic, '"live reply"');
		expect(said(timelineOf(e, topic), /./)).toEqual(['root', ...expected, 'live reply']);
		expect(said(timelineOf(e, pins), /./)).toEqual(['root']);
	} finally {
		link.stop();
	}
}, 60_000);

test('paging both ways from a search result preserves both ends and skips duplicate events', async () => {
	const requested = Promise.withResolvers<void>();
	const resume = Promise.withResolvers<void>();
	const sent = Promise.withResolvers<void>();
	const reply = (body: string) => ({
		...message(body),
		content: { ...message(body).content, 'm.relates_to': { rel_type: 'm.thread', event_id: '$root' } }
	});
	const link = proxyLink(HS, 0, async (url) => {
		if (url.pathname.includes('/send/')) await sent.promise;
		if (url.pathname.includes('/context/')) return Response.json({ event: reply('hit'), events_after: [reply('unrelated')], start: 'before', end: 'after' });
		if (!url.pathname.endsWith('/messages')) return;
		switch (url.searchParams.get('from')) {
			case 'before': return Response.json({ chunk: [message('hit')], end: 'earlier' });
			case 'earlier': return Response.json({ chunk: [message('first'), message('first')] });
			case 'after':
				requested.resolve();
				await resume.promise;
				return Response.json({ chunk: [message('last'), message('last')] });
		}
	});
	const e = new Engine();
	engines.push(e);
	try {
		await e.signIn(link.url, 'ana', PASSWORD);
		await e.until('rooms', '"Read"');
		const topic = `timeline:${readId}|at:$hit`;
		const args = { roomId: readId, threadRoot: 'at:$hit' };
		await e.run('subscribe', topic);
		const forward = e.call('paginateForward', args);
		await requested.promise;
		const start = await e.call('paginate', args);
		resume.resolve();
		expect([start, await forward]).toEqual([true, true]);
		// The selected reply belongs in this window. Today's outgoing message only belongs in the live room.
		await e.run('subscribe', `timeline:${readId}`);
		await e.call('send', { roomId: readId, body: 'outgoing' });
		await e.until(`timeline:${readId}`, '"outgoing"');
		expect(said(timelineOf(e, topic), /./)).toEqual(['first', 'hit', 'last']);
	} finally {
		resume.resolve();
		sent.resolve();
		link.stop();
	}
}, 60_000);

/** The timeline on `topic` as the app holds it after every update the engine sent; a diff that doesn't follow on from the version before it fails the test. */
function timelineOf(e: Engine, topic: string): TimelineState {
	let s: TimelineState | undefined;
	for (const x of e.events) {
		if (x.ev !== topic) continue;
		const t = x.data as TimelineEvent;
		if (!s && t.kind === 'pagination') continue;
		const next = applyTimeline(s, t);
		if (next === 'stale') throw new Error(`a diff on ${topic} that doesn't follow on from version ${s?.v}`);
		s = next;
	}
	if (!s) throw new Error(`no timeline on ${topic}`);
	return s;
}

/** What the text messages in `s` say, oldest first: those `which` matches. */
function said(s: TimelineState, which: RegExp) {
	return s.items
		.filter((i): i is TEvent => i.kind === 'event')
		.map((i) => (i.content.type === 'text' ? i.content.body : ''))
		.filter((b) => which.test(b));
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
	const link = proxyLink(HS, 400);
	const ana = new Engine();
	engines.push(ana);
	try {
		await ana.signIn(link.url, 'ana', PASSWORD);
		await ana.until('rooms', '"Native"');
		await ana.run('subscribe', `timeline:${roomId}`);
		await ana.call('send', { roomId, body: 'react to this' });
		await ana.until(`timeline:${roomId}`, '"state":"sent"');
		const target = await ana.call('searchMessages', { term: 'react to this', roomIds: [roomId], limit: 1 }).then((h: { eventId: string }[]) => h[0]?.eventId);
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

test('an encrypted preview and its full-size media need only one download', async () => {
	const { account } = await import('../bench/matrix.ts');
	const me = await account('photographer');
	const roomId = await me.createRoom({
		name: 'Gallery',
		initial_state: [{ type: 'm.room.encryption', state_key: '', content: { algorithm: 'm.megolm.v1.aes-sha2' } }]
	});
	const topic = 'timeline:' + roomId;
	let downloads = 0;
	const proxy = proxyLink(HS, 0, async (url) => {
		if (url.pathname.includes('/media/download/')) downloads++;
		return undefined;
	});
	const view = new Engine();
	try {
		await view.signIn(proxy.url, 'photographer', PASSWORD);
		await view.until('rooms', 'Gallery');
		await view.run('subscribe', topic);
		const data = await Bun.file(new URL('../static/apple-touch-icon.png', import.meta.url)).bytes();
		await view.run('sendAttachment', {
			roomId, localId: 'photo', filename: 'photo.png', mimetype: 'image/png', kind: 'image', width: 180, height: 180
		}, Buffer.from(data).toString('hex'));
		const source = await view.when(() => {
			for (const row of timelineOf(view, topic).items) {
				if (row.kind === 'event' && !row.isLocal && row.content.type === 'media') return row.content.media.source;
			}
		}, 'the synced photo');
		expect(JSON.parse(source).file).toBeDefined();
		expect((await view.run('media', source, 128, 128)).bytes).toBe(data.length);
		// A subsequent durable send also flushes the earlier cache write.
		await view.call('send', { roomId, body: 'next' });
		await view.run('close');
		await view.run('open', view.dir, view.key, false);
		expect((await view.run('media', source)).bytes).toBe(data.length);
		expect(downloads).toBe(1);
	} finally {
		view.stop();
		proxy.stop();
	}
}, 65_536);

test('a media rate limit exhausts one request budget and a manual retry can recover', async () => {
	const { account } = await import('../bench/matrix.ts');
	await account('limited');
	let attempts = 0;
	const proxy = proxyLink(HS, 0, async (url) => {
		if (!url.pathname.includes('/media/download/')) return;
		if (++attempts <= 4) {
			return Response.json({ errcode: 'M_LIMIT_EXCEEDED', error: 'Slow down', retry_after_ms: 1 }, { status: 429 });
		}
		return new Response('ready');
	});
	const view = new Engine();
	try {
		await view.signIn(proxy.url, 'limited', PASSWORD);
		const source = 'mxc://test.local/limited';
		await expect(view.run('media', source)).rejects.toThrow('Slow down');
		expect(attempts).toBe(4);
		expect((await view.run('media', source)).bytes).toBe(5);
		expect(attempts).toBe(5);
	} finally {
		view.stop();
		proxy.stop();
	}
}, 32_768);

test('retry replaces a cached incomplete video and normal opens reuse the repaired copy', async () => {
	const { account } = await import('../bench/matrix.ts');
	await account('retryvideo');
	let attempts = 0;
	const proxy = proxyLink(HS, 0, async (url) => {
		if (!url.pathname.includes('/media/download/')) return;
		return new Response(++attempts === 1 ? 'short' : 'complete', { headers: { 'content-type': 'video/mp4' } });
	});
	const view = new Engine();
	try {
		await view.signIn(proxy.url, 'retryvideo', PASSWORD);
		const source = 'mxc://test.local/incomplete';
		expect((await view.run('media', source)).bytes).toBe(5);
		await view.run('close');
		await view.run('open', view.dir, view.key, false);
		expect((await view.run('media', source)).bytes).toBe(5);
		expect(attempts).toBe(1);
		expect((await view.run('media', source, null, null, true)).bytes).toBe(8);
		await view.run('close');
		await view.run('open', view.dir, view.key, false);
		expect((await view.run('media', source)).bytes).toBe(8);
		expect(attempts).toBe(2);
	} finally {
		view.stop();
		proxy.stop();
	}
}, 32_768);

test('shared settings arrive on initial sync, after edits on a second device and on restart', async () => {
	const { account } = await import('../bench/matrix.ts');
	const other = await account('settings');
	const key = 'network.aza.chat.reactions';
	const order = 'network.aza.chat.space_order';
	const privacy = 'network.aza.chat.privacy';
	await other.accountData(key, { reactions: ['🌐', '👍', 2, null, '❤️'] });
	await other.accountData(privacy, { typing: false, presence: false, readReceipts: true });
	await other.accountData(order, { order: ['!later:test.local', '!earlier:test.local'] });
	await other.accountData('chat.test.unrelated', { unused: 'keep out of settings' });
	const device = new Engine();
	try {
		await device.signIn(HS, 'settings', PASSWORD);
		const initial = await device.until('settings', '🌐');
		expect(initial.data).toEqual({
			reactions: ['🌐', '👍', '❤️'], spaceOrder: ['!later:test.local', '!earlier:test.local'],
			privacy: { typing: false, presence: false, readReceipts: true }, ignored: []
		});
		await other.accountData(key, { reactions: ['🧭'] });
		await device.until('settings', '🧭', 16_384);
		await device.run('close');
		device.events.length = 0;
		await device.run('open', device.dir, device.key, true);
		expect((await device.until('settings', '🧭')).data).toEqual({ ...(initial.data as object), reactions: ['🧭'] });
	} finally { device.stop(); }
}, 32_768);

test('overlapping ignore edits do not lose a new entry when the first request fails', async () => {
	const { account } = await import('../bench/matrix.ts');
	await account('ignorelist');
	const first = Promise.withResolvers<void>();
	const release = Promise.withResolvers<void>();
	let requests = 0;
	const proxy = proxyLink(HS, 0, async (url) => {
		if (url.pathname.endsWith('/account_data/m.ignored_user_list') && ++requests === 1) {
			first.resolve();
			await release.promise;
			return Response.json({ error: 'Edit refused', errcode: 'M_FORBIDDEN' }, { status: 403 });
		}
	});
	const device = new Engine();
	try {
		await device.signIn(proxy.url, 'ignorelist', PASSWORD);
		await device.until('settings', 'presence');
		const rejected = device.call('ignoreUser', '@first:test.local').catch((e: Error) => e.message);
		await first.promise;
		const accepted = device.call('ignoreUser', '@second:test.local');
		release.resolve();
		expect(await rejected).toBe('Edit refused');
		await accepted;
		expect(await device.call('ignoredUsers')).toEqual(['@second:test.local']);
		const latest = device.events.filter((e) => e.ev === 'settings').at(-1);
		expect((latest?.data as { ignored: string[] })?.ignored).toEqual(['@second:test.local']);
	} finally {
		release.resolve();
		device.stop();
		proxy.stop();
	}
}, 32_768);
