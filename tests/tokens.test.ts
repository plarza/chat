// The session and sends as a phone meets them over hours, in minutes: access tokens that last a
// minute, so every request may find its token stale. The native engine (as the iPhone runs it),
// against vmhs, which ends a session when a refresh token it has replaced comes back.
//
//   bun test tests/tokens.test.ts      (needs ssh to azalab-1, and Rust)
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { buildDriver, Engine, removeStores } from './engine-driver';
import { removeHomeservers, startHomeserver } from './homeserver';

const name = `chat-test-tokens-${process.pid}`;
const PASSWORD = 'bench-password';

let HS = '';
let roomId = '';
let ben: Awaited<ReturnType<typeof import('../bench/matrix.ts').account>>;
const engines: Engine[] = [];
const servers: { stop: () => void }[] = [];

beforeAll(async () => {
	const built = buildDriver();
	// A minute: the engine refreshes a token a minute before it expires, so here at once.
	HS = await startHomeserver(name, { serverName: 'test.local', registrationToken: 'bench', accessTokenLifetimeSecs: 65 });
	await built;
	process.env.BENCH_HS = HS;
	process.env.BENCH_SERVER_NAME = 'test.local';
	const { account } = await import('../bench/matrix.ts');
	const ana = await account('ana');
	ben = await account('ben');
	roomId = await ana.createRoom({ name: 'Tokens', invite: [ben.userId] });
	await ben.join(roomId);
}, 900_000);

afterAll(async () => {
	for (const e of engines) e.stop();
	for (const s of servers) s.stop();
	await removeHomeservers([name]);
	removeStores();
});

test('the app and its notification extension refresh in turns on one store, and the session lives', async () => {
	const app = new Engine();
	engines.push(app);
	await app.signIn(HS, 'ana', PASSWORD);
	await app.until('rooms', `"id":"${roomId}"`);
	await app.run('subscribe', `timeline:${roomId}`);

	// Notifications while the app is open: each opens the store to look, and refreshes the token
	// it finds there, which the app's own (in memory) then isn't.
	for (let i = 0; i < 8; i++) {
		const eventId = await ben.send(roomId, { msgtype: 'm.text', body: `ping ${i}` });
		const look = new Engine({ dir: app.dir, key: app.key });
		engines.push(look);
		try {
			await look.run('open', app.dir, app.key, false);
			const n = await look.call('notification', { roomId, eventId, catchUp: true });
			expect(n.text).toBe(`ping ${i}`);
			// And a request of its own (an encrypted chat's keys, in the app): one with the token it found.
			await look.call('setAccountData', { type: 'network.aza.chat.test', content: { look: i } });
		} finally {
			await look.run('close');
			look.stop();
		}
		expect(look.events.filter((e) => e.ev === 'signedOut')).toEqual([]);
		await Bun.sleep(12_000);
	}
	expect(app.events.filter((e) => e.ev === 'signedOut')).toEqual([]);
	// Still signed in at the server, and syncing.
	await ben.send(roomId, { msgtype: 'm.text', body: 'still here' });
	await app.until(`timeline:${roomId}`, 'still here', 60_000);
	await app.call('send', { roomId, body: 'and so am I' });
	await app.until(`timeline:${roomId}`, '"state":"sent"', 60_000);
}, 300_000);

test('a file goes up whatever the token, refreshed under it', async () => {
	const app = engines[0];
	// Long enough that the token the app holds has expired: the upload refreshes it, as a request does.
	await Bun.sleep(70_000);
	const bytes = new TextEncoder().encode('uploaded with a stale token');
	await app.run('sendAttachment', { roomId, localId: 'stale1', filename: 'stale.txt', mimetype: 'text/plain', kind: 'file' }, Buffer.from(bytes).toString('hex'));
	const sent = await app.until(`timeline:${roomId}`, '"filename":"stale.txt"', 60_000);
	expect(JSON.stringify(sent.data)).not.toContain('"state":"failed"');
	await app.until(`timeline:${roomId}`, 'mxc://', 60_000);
	expect(app.events.filter((e) => e.ev === 'signedOut')).toEqual([]);
}, 180_000);

/** The first object in `v` that `pick` picks, however deep. */
function find(v: unknown, pick: (o: Record<string, any>) => boolean): Record<string, any> | undefined {
	if (!v || typeof v !== 'object') return;
	if (!Array.isArray(v) && pick(v as Record<string, any>)) return v as Record<string, any>;
	for (const x of Object.values(v)) {
		const hit = find(x, pick);
		if (hit) return hit;
	}
}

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
	servers.push(server);
	return `http://localhost:${server.port}`;
}

test('a photo on its way when the app goes to the background goes when it comes back', async () => {
	const app = engines[0];
	const phone = new Engine();
	engines.push(phone);
	await phone.signIn(slowLink(1_500), 'ben', PASSWORD);
	await phone.until('rooms', `"id":"${roomId}"`);
	await phone.run('subscribe', `timeline:${roomId}`);

	const bytes = crypto.getRandomValues(new Uint8Array(256 * 1024));
	await phone.run('sendAttachment', { roomId, localId: 'away1', filename: 'away.jpg', mimetype: 'image/jpeg', kind: 'image', width: 4, height: 4 }, Buffer.from(bytes).toString('hex'));
	// Closed while it's still going up, as the app closes the engine in the background.
	await phone.until(`timeline:${roomId}`, '"filename":"away.jpg"');
	await phone.run('close');
	await phone.run('open', phone.dir, phone.key, true);
	// Shown again from the store, and sent.
	await phone.until('rooms', `"id":"${roomId}"`);
	await phone.run('subscribe', `timeline:${roomId}`);
	const got = await app.until(`timeline:${roomId}`, '"filename":"away.jpg"', 90_000);
	const source = find(got.data, (o) => o.filename === 'away.jpg')?.media?.source;
	expect(source).toBeTruthy();
	const media = await app.run('media', source);
	expect(media.bytes).toBe(bytes.length);
}, 180_000);
