// The engine as the iPhone runs it, end to end: native (sdk/, not wasm), through the same interface
// Swift calls (sdk/src/ffi.rs), against matrix.aza.network's homeserver (vmhs on azalab-1, by
// tests/homeserver.ts). Two accounts, each on an engine of its own, talk in an encrypted chat.
//
//   bun test tests/engine.test.ts      (needs ssh to azalab-1, and Rust)
//
// sdk/examples/driver.rs is the engine with JSON on stdin and stdout.
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { buildDriver, Engine, removeStores } from './engine-driver';
import { removeHomeservers, startHomeserver } from './homeserver';

const name = `chat-test-engine-${process.pid}`;

let HS = '';
let roomId = '';
let readId = '';
let unreadId = '';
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
	expect(since.filter((e) => e.ev === `timeline:${roomId}` && JSON.stringify(e.data).includes('"type":"unsupported"'))).toEqual([]);
	// Nor is it the chat's latest message.
	const latest = since
		.filter((e) => e.ev === 'rooms')
		.flatMap((e) => (e.data as { rooms: { id: string; latest?: { text: string; isOwn: boolean } }[] }).rooms)
		.filter((r) => r.id === roomId)
		.map((r) => r.latest);
	expect(latest.filter((l) => l?.isOwn && l.text === '')).toEqual([]);
}, 60_000);

test('a file goes up encrypted, and the other account downloads and decrypts it', async () => {
	const [ana, ben] = engines;
	const bytes = new TextEncoder().encode('the native engine uploads this');
	await ana.run('sendAttachment', { roomId, localId: 'up1', filename: 'note.txt', mimetype: 'text/plain', kind: 'file' }, Buffer.from(bytes).toString('hex'));
	await ana.until('upload:up1', `"total":${bytes.length}`);
	const ev = await ben.until(`timeline:${roomId}`, '"filename":"note.txt"');
	const source = JSON.stringify(ev.data).match(/"source":"((?:[^"\\]|\\.)*)"/)?.[1];
	expect(source).toBeTruthy();
	const media = await ben.run('media', JSON.parse(`"${source}"`));
	expect(media.bytes).toBe(bytes.length);
}, 120_000);

test('reopened, the store shows the chats before the network answers', async () => {
	const ana = engines[0];
	await ana.run('close');
	// Closed, it holds nothing of the store open: iOS kills an app that's suspended holding a lock
	// on a file it shares, and the app closes the engine when it goes to the background.
	const open = (await Bun.$`lsof -p ${ana.pid}`.nothrow().text()).split('\n').filter((l) => l.includes(ana.dir));
	expect(open).toEqual([]);
	ana.events.length = 0;
	const t = performance.now();
	await ana.run('open', ana.dir, ana.key, null, false);
	await ana.until('rooms', '"Native"', 5_000);
	expect(performance.now() - t).toBeLessThan(2_000);
}, 30_000);
