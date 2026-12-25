// The push gateway, end to end: the real gateway as its own process, posted to as a homeserver
// posts, sending to a stand-in for Apple's push service over HTTP/2.
//
//   bun test tests/push.test.ts      CHAT_PUSH=<a gateway already built>
//
// A message becomes a placeholder alert the phone's extension fills in, with the event and room
// for it to fetch; a count with no event only sets the badge; a token Apple has given up on, or
// an app id it doesn't know, goes back as rejected so the homeserver drops the pusher.
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { createServer, constants, type Http2Server, type ServerHttp2Stream } from 'node:http2';
import { generateKeyPairSync } from 'node:crypto';
import { mkdtempSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { spawn, type Subprocess } from 'bun';

const PORT = 8395;
const GONE = 'dead'.repeat(16);
const GONE_AT = 1_790_000_000;
const BUSY = 'b1'.repeat(32);
const WRONG = 'c2'.repeat(32);
/** How many more times Apple is busy. */
let busy = 0;
const TOKEN = 'ab12'.repeat(16);

interface Received {
	path: string;
	headers: Record<string, string>;
	body: Record<string, any>;
}
const received: Received[] = [];
let apple: Http2Server;
let gateway: Subprocess<'ignore', 'pipe', 'inherit'>;
let publicKey: CryptoKey;

beforeAll(async () => {
	const pair = generateKeyPairSync('ec', { namedCurve: 'P-256' });
	const dir = mkdtempSync(join(tmpdir(), 'push-test-'));
	const keyFile = join(dir, 'key.p8');
	writeFileSync(keyFile, pair.privateKey.export({ type: 'pkcs8', format: 'pem' }));
	publicKey = await crypto.subtle.importKey('spki', pair.publicKey.export({ type: 'spki', format: 'der' }), { name: 'ECDSA', namedCurve: 'P-256' }, false, ['verify']);

	apple = createServer();
	apple.on('stream', (stream: ServerHttp2Stream, headers) => {
		let data = '';
		stream.setEncoding('utf8');
		stream.on('data', (c: string) => (data += c));
		stream.on('end', () => {
			const path = String(headers[constants.HTTP2_HEADER_PATH]);
			received.push({ path, headers: Object.fromEntries(Object.entries(headers).map(([k, v]) => [k, String(v)])), body: JSON.parse(data) });
			if (path.endsWith(BUSY) && busy-- > 0) {
				stream.respond({ [constants.HTTP2_HEADER_STATUS]: 503, 'retry-after': '1' });
				stream.end(JSON.stringify({ reason: 'ServiceUnavailable' }));
			} else if (path.endsWith(WRONG)) {
				stream.respond({ [constants.HTTP2_HEADER_STATUS]: 400 });
				stream.end(JSON.stringify({ reason: 'DeviceTokenNotForTopic' }));
			} else if (path.endsWith(GONE)) {
				stream.respond({ [constants.HTTP2_HEADER_STATUS]: 410 });
				stream.end(JSON.stringify({ reason: 'Unregistered', timestamp: GONE_AT * 1000 }));
			} else {
				stream.respond({ [constants.HTTP2_HEADER_STATUS]: 200 });
				stream.end();
			}
		});
	});
	await new Promise<void>((r) => apple.listen(0, '127.0.0.1', r));
	const origin = `http://127.0.0.1:${(apple.address() as { port: number }).port}`;

	const push = new URL('../push/', import.meta.url).pathname;
	if (!process.env.CHAT_PUSH) await Bun.$`cargo build --quiet --target-dir target`.cwd(push);
	gateway = spawn([process.env.CHAT_PUSH ?? `${push}target/debug/chat-push`], {
		env: {
			...process.env,
			PUSH_LISTEN: `127.0.0.1:${PORT}`,
			APNS_KEY_FILE: keyFile,
			APNS_KEY_ID: 'KEY1234567',
			APNS_TEAM_ID: 'TEAM123456',
			APNS_PRODUCTION: origin,
			APNS_SANDBOX: origin
		},
		stdin: 'ignore',
		stdout: 'pipe',
		stderr: 'inherit'
	});
	for (let tries = 0; !(await fetch(`http://127.0.0.1:${PORT}/healthz`).then((r) => r.ok, () => false)); tries++) {
		if (tries > 200 || gateway.exitCode !== null) throw new Error('the gateway never answered');
		await Bun.sleep(50);
	}
});

afterAll(() => {
	gateway?.kill();
	apple?.close();
});

const notify = (notification: unknown) =>
	fetch(`http://127.0.0.1:${PORT}/_matrix/push/v1/notify`, { method: 'POST', body: JSON.stringify({ notification }) }).then(async (r) => ({ status: r.status, body: await r.json() }));

test('a message becomes an alert for the extension to fill in, signed with the team key', async () => {
	received.length = 0;
	const r = await notify({
		event_id: '$event',
		room_id: '!room:example.org',
		counts: { unread: 3 },
		prio: 'high',
		devices: [{ app_id: 'network.aza.chat.ios', pushkey: TOKEN, tweaks: { sound: 'default' } }]
	});
	expect(r).toEqual({ status: 200, body: { rejected: [] } });
	expect(received).toHaveLength(1);
	const [got] = received;
	expect(got.path).toBe(`/3/device/${TOKEN}`);
	expect(got.headers['apns-topic']).toBe('network.aza.chat');
	expect(got.headers['apns-push-type']).toBe('alert');
	expect(got.headers['apns-priority']).toBe('10');
	// Sent twice, it shows once.
	expect(got.headers['apns-collapse-id']).toBe('$event');
	expect(got.body).toEqual({
		aps: { alert: { title: 'Chat', body: 'New message' }, 'mutable-content': 1, sound: 'default', badge: 3, 'thread-id': '!room:example.org' },
		room_id: '!room:example.org',
		event_id: '$event'
	});

	// Apple's token: ES256 over the header and claims, from the team, with the key's id.
	const [head, claims, sig] = got.headers.authorization.replace(/^bearer /i, '').split('.');
	expect(JSON.parse(Buffer.from(head, 'base64url').toString())).toEqual({ alg: 'ES256', kid: 'KEY1234567' });
	expect(JSON.parse(Buffer.from(claims, 'base64url').toString()).iss).toBe('TEAM123456');
	const ok = await crypto.subtle.verify({ name: 'ECDSA', hash: 'SHA-256' }, publicKey, Buffer.from(sig, 'base64url'), new TextEncoder().encode(`${head}.${claims}`));
	expect(ok).toBe(true);
});

test('a count without an event only sets the badge, quietly', async () => {
	received.length = 0;
	const r = await notify({ counts: { unread: 0 }, devices: [{ app_id: 'network.aza.chat.ios.dev', pushkey: TOKEN }] });
	expect(r.body).toEqual({ rejected: [] });
	expect(received[0].body).toEqual({ aps: { badge: 0 } });
	expect(received[0].headers['apns-priority']).toBe('5');
});

test("tokens Apple has given up on, and app ids it doesn't serve, are rejected", async () => {
	received.length = 0;
	const r = await notify({
		event_id: '$e',
		room_id: '!r:x',
		devices: [
			{ app_id: 'network.aza.chat.ios', pushkey: GONE },
			{ app_id: 'im.other.app', pushkey: TOKEN },
			{ app_id: 'network.aza.chat.ios', pushkey: TOKEN }
		]
	});
	expect(r.body.rejected.sort()).toEqual([GONE, TOKEN].sort());
	// The unknown app id never reaches Apple.
	expect(received.map((x) => x.path).sort()).toEqual([`/3/device/${GONE}`, `/3/device/${TOKEN}`].sort());
});

test('a phone that registered again after Apple saw the app go keeps its pusher', async () => {
	const device = (pushkey_ts: number) => ({ app_id: 'network.aza.chat.ios', pushkey: GONE, pushkey_ts });
	expect((await notify({ event_id: '$e', devices: [device(GONE_AT + 9)] })).body).toEqual({ rejected: [] });
	expect((await notify({ event_id: '$e', devices: [device(GONE_AT - 9)] })).body).toEqual({ rejected: [GONE] });
});

test('a mistake of ours never costs a phone its notifications', async () => {
	expect(await notify({ event_id: '$e', devices: [{ app_id: 'network.aza.chat.ios', pushkey: WRONG }] })).toEqual({ status: 200, body: { rejected: [] } });
});

test('while Apple is busy it is asked again', async () => {
	received.length = 0;
	busy = 1;
	expect(await notify({ event_id: '$e', devices: [{ app_id: 'network.aza.chat.ios', pushkey: BUSY }] })).toEqual({ status: 200, body: { rejected: [] } });
	expect(received).toHaveLength(2);
});

test('anything else is refused as the spec says', async () => {
	const get = await fetch(`http://127.0.0.1:${PORT}/_matrix/push/v1/notify`);
	expect(get.status).toBe(405);
	const bad = await fetch(`http://127.0.0.1:${PORT}/_matrix/push/v1/notify`, { method: 'POST', body: 'nope' });
	expect((await bad.json()).errcode).toBe('M_NOT_JSON');
	const empty = await fetch(`http://127.0.0.1:${PORT}/_matrix/push/v1/notify`, { method: 'POST', body: '{}' });
	expect((await empty.json()).errcode).toBe('M_BAD_JSON');
});
