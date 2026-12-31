// A server ends a session and not the account: nothing on the device is lost, and signing in again goes on in the same store, as the same device. Through
// core/tests/tools/driver.c, as tests/engine.test.ts.
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { buildDriver, Engine, proxyLink, removeStores } from './engine-driver';
import { removeHomeservers, startHomeserver } from './homeserver';

const name = `chat-test-signout-${process.pid}`;
const PASSWORD = 'bench-password';
let HS = '';
let ben: Engine;
const engines: Engine[] = [];
const encrypted = [{ type: 'm.room.encryption', state_key: '', content: { algorithm: 'm.megolm.v1.aes-sha2' } }];

beforeAll(async () => {
	const built = buildDriver();
	HS = await startHomeserver(name, { serverName: 'test.local', registrationToken: 'bench' });
	await built;
	process.env.BENCH_HS = HS;
	process.env.BENCH_SERVER_NAME = 'test.local';
	const { account } = await import('../bench/matrix.ts');
	await account('ana');
	await account('ben');
	ben = new Engine();
	engines.push(ben);
	await ben.signIn(HS, 'ben', PASSWORD);
}, 120_000);

afterAll(async () => {
	for (const e of engines) e.stop();
	removeStores();
	await removeHomeservers([name]);
}, 60_000);

/** Signs in again as the device there was, and opens the store there was. */
async function again(e: Engine, hs: string, device: string) {
	await e.run('discover', hs);
	const who = await e.run('loginPassword', 'ana', PASSWORD, 'Chat engine test', device);
	expect(who).toMatchObject({ userId: '@ana:test.local', deviceId: device });
	e.events.length = 0;
	return e.open();
}

test('a soft sign-out costs nothing: messages, keys and what was still to go out', async () => {
	const { account } = await import('../bench/matrix.ts');
	const [ana, him] = [await account('ana'), await account('ben')];
	const room = await ana.createRoom({ name: 'Soft', invite: [him.userId], initial_state: encrypted });
	await him.join(room);
	let refuse = false;
	const link = proxyLink(HS, 0, async (url) => {
		if (refuse && !url.pathname.endsWith('/login') && !url.pathname.includes('well-known') && !url.pathname.endsWith('/versions'))
			return Response.json({ errcode: 'M_UNKNOWN_TOKEN', error: 'Gone', soft_logout: true }, { status: 401 });
	});
	const e = new Engine();
	engines.push(e);
	try {
		const { deviceId } = await e.signIn(link.url, 'ana', PASSWORD);
		await e.until('rooms', '"Soft"');
		await ben.until('rooms', '"Soft"');
		await e.subscribe(`timeline:${room}`);
		await ben.subscribe(`timeline:${room}`);
		await ben.call('send', { roomId: room, body: 'before it' });
		await e.until(`timeline:${room}`, 'before it');
		await e.call('send', { roomId: room, body: 'heard' });
		await ben.until(`timeline:${room}`, '"heard"');

		refuse = true;
		await e.call('send', { roomId: room, body: 'still to go out' });
		const gone = await e.until('signedOut', 'soft');
		expect(gone.data).toEqual({ soft: true });
		await e.run('close');
		await ben.call('send', { roomId: room, body: 'said meanwhile' });
		refuse = false;

		// Another device's sign-in isn't this store's, and leaves it as it is.
		await e.run('discover', link.url);
		const other = await e.run('loginPassword', 'ana', PASSWORD, 'Another');
		expect(other.deviceId).not.toBe(deviceId);
		await expect(e.open()).rejects.toThrow('another device');
		await e.run('close');

		expect(await again(e, link.url, deviceId)).toEqual({ userId: '@ana:test.local', deviceId });
		await e.subscribe(`timeline:${room}`);
		await e.until(`timeline:${room}`, 'said meanwhile');
		await e.until(`timeline:${room}`, 'before it');
		await ben.until(`timeline:${room}`, 'still to go out');
		await e.call('send', { roomId: room, body: 'and on' });
		await ben.until(`timeline:${room}`, 'and on');
		await e.run('close');
	} finally {
		link.stop();
	}
}, 180_000);

test('a device the server forgot has its keys there again', async () => {
	const { account } = await import('../bench/matrix.ts');
	const [ana, him] = [await account('ana'), await account('ben')];
	const e = new Engine();
	engines.push(e);
	const { deviceId } = await e.signIn(HS, 'ana', PASSWORD);
	const keys = async () => {
		const all = await him.call('POST', '/_matrix/client/v3/keys/query', { device_keys: { '@ana:test.local': [] } });
		return all.device_keys['@ana:test.local']?.[deviceId]?.keys as Record<string, string> | undefined;
	};
	const until = async <T>(check: () => Promise<T | undefined>) => {
		for (let i = 0; i < 300; i++) {
			const v = await check();
			if (v) return v;
			await Bun.sleep(100);
		}
		throw new Error('never');
	};
	const first = await until(keys);
	const path = `/_matrix/client/v3/devices/${deviceId}`;
	const asked = await fetch(`${HS}${path}`, { method: 'DELETE', headers: { authorization: `Bearer ${ana.token}` }, body: '{}' });
	const { session } = (await asked.json()) as { session: string };
	await ana.call('DELETE', path, { auth: { type: 'm.login.password', identifier: { type: 'm.id.user', user: 'ana' }, password: PASSWORD, session } });
	await e.until('signedOut', 'soft');
	await e.run('close');
	expect(await keys()).toBeUndefined();

	await again(e, HS, deviceId);
	expect(await until(keys)).toEqual(first);
	const room = await ana.createRoom({ name: 'Forgotten', invite: [him.userId], initial_state: encrypted });
	await him.join(room);
	await ben.until('rooms', '"Forgotten"');
	await e.until('rooms', '"Forgotten"');
	await e.subscribe(`timeline:${room}`);
	await ben.call('send', { roomId: room, body: 'it can be written to' });
	await e.until(`timeline:${room}`, 'it can be written to');
}, 180_000);

/** An account server before the homeserver: its page is left out, for whoever signs in there is let in at once. Its tokens are good until `refuse` says otherwise. */
function accounts() {
	const it = { refuse: undefined as undefined | (() => Response), refreshed: 0, clients: 0, devices: [] as string[] };
	const codes = new Map<string, string>();
	const token = async (device: string, last: string) => {
		const r = await fetch(`${HS}/_matrix/client/v3/login`, { method: 'POST', body: JSON.stringify({ type: 'm.login.password', identifier: { type: 'm.id.user', user: 'ana' }, password: PASSWORD, device_id: device }) });
		const { access_token } = (await r.json()) as { access_token: string };
		// Good for so short that the engine asks for a new one within seconds (it does a minute before the end).
		return Response.json({ access_token, token_type: 'Bearer', refresh_token: `${device} ${Number(last) + 1}`, expires_in: 62 });
	};
	const link = proxyLink(HS, 0, async (url, _, req) => {
		const here = `http://${url.host}`;
		if (url.pathname.endsWith('/auth_metadata'))
			return Response.json({ issuer: here, authorization_endpoint: `${here}/authorize`, token_endpoint: `${here}/token`, registration_endpoint: `${here}/clients`, response_types_supported: ['code'], grant_types_supported: ['authorization_code', 'refresh_token'] });
		if (url.pathname === '/clients') return it.clients++, Response.json({ client_id: `client-${it.clients}` });
		if (url.pathname !== '/token') return;
		const form = new URLSearchParams(await req.text());
		if (form.get('grant_type') === 'authorization_code') return token(codes.get(form.get('code')!)!, '0');
		if (it.refuse) return it.refuse();
		it.refreshed++;
		const [device, last] = form.get('refresh_token')!.split(' ');
		return token(device, last);
	});
	/** What somebody does on the server's page: the address it sends them back to. */
	const allow = (address: string) => {
		const q = new URL(address).searchParams, device = q.get('scope')!.match(/device:(\S+)/)![1], code = crypto.randomUUID();
		codes.set(code, device);
		it.devices.push(device);
		return `${q.get('redirect_uri')}?code=${code}&state=${q.get('state')}`;
	};
	return Object.assign(it, { link, allow });
}

test('an account server that takes the session back softly: the same device signs in again there', async () => {
	const { account } = await import('../bench/matrix.ts');
	const [ana, him] = [await account('ana'), await account('ben')];
	const room = await ana.createRoom({ name: 'By the page', invite: [him.userId], initial_state: encrypted });
	await him.join(room);
	const server = accounts();
	const e = new Engine();
	engines.push(e);
	const signIn = async (on?: string) => {
		expect(JSON.parse(await e.run('discover', server.link.url)).supportsOAuth).toBe(true);
		return e.run('finishOAuth', server.allow(await e.run('startOAuth', 'chat.test:/back', 'https://chat.test', 'Chat', on)));
	};
	/** Its token is due for another, and it has a reason to ask for something: without one its long poll goes on for half a minute. */
	const due = async (n: string) => {
		await Bun.sleep(2_500);
		await ben.call('send', { roomId: room, body: `due ${n}` });
	};
	try {
		const who = await signIn();
		expect(who.deviceId).toBe(server.devices[0]);
		const { deviceId } = await e.open();
		expect(deviceId).toBe(who.deviceId);
		await e.until('rooms', '"By the page"');
		await ben.until('rooms', '"By the page"');
		await e.subscribe(`timeline:${room}`);
		await ben.subscribe(`timeline:${room}`);
		await ben.call('send', { roomId: room, body: 'the first' });
		await e.until(`timeline:${room}`, 'the first');
		// The token is changed for another meanwhile, and nobody notices. A server that is only away for a moment changes nothing either.
		await due('one');
		await e.until(`timeline:${room}`, 'due one');
		while (!server.refreshed) await Bun.sleep(100);
		server.refuse = () => new Response('busy', { status: 503 });
		await due('two');
		await Bun.sleep(2_000);
		expect(e.events.some((x) => x.ev === 'signedOut')).toBe(false);
		server.refuse = undefined;
		await ben.call('send', { roomId: room, body: 'the second' });
		await e.until(`timeline:${room}`, 'the second');

		server.refuse = () => Response.json({ error: 'invalid_grant', error_description: 'The session was ended' }, { status: 400 });
		await due('three');
		expect((await e.until('signedOut', 'soft', 30_000)).data).toEqual({ soft: true });
		await e.call('send', { roomId: room, body: 'written while out' }).catch(() => {});
		await e.run('close');
		await ben.call('send', { roomId: room, body: 'the third' });
		server.refuse = undefined;

		expect(await signIn(deviceId)).toMatchObject({ userId: '@ana:test.local', deviceId });
		expect(server.devices).toEqual([deviceId, deviceId]);
		e.events.length = 0;
		expect((await e.open()).deviceId).toBe(deviceId);
		await e.subscribe(`timeline:${room}`);
		for (const text of ['the first', 'the second', 'the third']) await e.until(`timeline:${room}`, text);
		await e.call('send', { roomId: room, body: 'and on by the page' });
		await ben.until(`timeline:${room}`, 'and on by the page');
		await e.run('close');
	} finally {
		server.link.stop();
	}
}, 180_000);

test('a homeserver that won’t change a spent token: soft, but for good where it says so', async () => {
	for (const [answer, soft] of [[{}, true], [{ soft_logout: false }, false]] as const) {
		let refuse = false;
		const link = proxyLink(HS, 0, async (url) => {
			// Every session has something to refresh with, whatever the homeserver behind this gives.
			if (url.pathname.endsWith('/login')) return;
			if (refuse && !url.pathname.includes('well-known') && !url.pathname.endsWith('/versions')) return Response.json({ errcode: 'M_UNKNOWN_TOKEN', error: 'Spent', ...answer }, { status: 401 });
		});
		const e = new Engine();
		engines.push(e);
		try {
			await e.signIn(link.url, 'ana', PASSWORD);
			await e.until('session', '"running"');
			refuse = true;
			expect((await e.until('signedOut', 'soft', 60_000)).data).toEqual({ soft });
			await e.run('close');
		} finally {
			link.stop();
		}
	}
}, 180_000);
