// A server ends a session and not the account: nothing on the device is lost, and signing in again goes on in the same store, as the same device. Through
// sdk/examples/driver.rs, as tests/engine.test.ts.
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
