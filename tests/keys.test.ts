// Encryption between devices: verifying one with another by emoji, recovery with the key, keys
// from the backup, and messages that can't be read until their key comes, or ever.
//
//   tests/remote.sh keys
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { buildDriver, Engine, proxyLink, removeStores } from './engine-driver';
import type { TEvent, TimelineState, VerificationFlow } from '../src/lib/protocol.ts';
import { removeHomeservers, startHomeserver } from './homeserver';

const name = `chat-test-keys-${process.pid}`;
const PASSWORD = 'bench-password';
const engines: Engine[] = [];
let HS = '';
let room = '';
let ana: Engine;
let ben: Engine;
let recovery = '';

const state = (e: Engine, topic: string) => e.events.findLast((x) => x.ev === topic)?.data as any;
const shown = (e: Engine) => (state(e, `timeline:${room}`) as TimelineState).items.filter((i): i is TEvent => i.kind === 'event');
const flow = (e: Engine, step: VerificationFlow['step']) => e.when(() => (state(e, 'verification')?.step === step ? (state(e, 'verification') as any) : undefined), `verification at ${step}`);
const verified = (e: Engine) => e.when(() => (state(e, 'crypto')?.verification === 'verified' ? true : undefined), 'verified');
async function device(user: string, hs = HS) {
	const e = new Engine();
	engines.push(e);
	await e.signIn(hs, user, PASSWORD);
	await e.until('rooms', '"Secret"');
	return e;
}

beforeAll(async () => {
	const built = buildDriver();
	HS = await startHomeserver(name, { serverName: 'test.local', registrationToken: 'bench' });
	await built;
	process.env.BENCH_HS = HS;
	process.env.BENCH_SERVER_NAME = 'test.local';
	const { account } = await import('../bench/matrix.ts');
	const [a, b] = [await account('ana'), await account('ben')];
	room = await a.createRoom({ name: 'Secret', invite: [b.userId], initial_state: [{ type: 'm.room.encryption', state_key: '', content: { algorithm: 'm.megolm.v1.aes-sha2' } }] });
	await b.join(room);
	[ana, ben] = [await device('ana'), await device('ben')];
	await verified(ana);
	await ana.subscribe(`timeline:${room}`);
	await ben.subscribe(`timeline:${room}`);
	for (let i = 0; i < 5; i++) {
		await ben.call('send', { roomId: room, body: `before ${i}` });
		await ana.until(`timeline:${room}`, `before ${i}"`);
	}
}, 900_000);

afterAll(async () => {
	for (const e of engines) e.stop();
	await removeHomeservers([name]);
	removeStores();
});

test('a new device verified by emoji reads what was said before it, and is trusted', async () => {
	const second = await device('ana');
	await second.when(() => (state(second, 'crypto')?.verification === 'unverified' ? true : undefined), 'not verified yet');
	await second.subscribe(`timeline:${room}`);
	// Nothing says before it: it had no key to any of it.
	await second.when(() => (shown(second).some((m) => m.content.type === 'utd') ? true : undefined), 'a message it can’t read');

	await second.call('requestVerification');
	const asked = await flow(ana, 'incoming');
	expect(asked.request.deviceId).toBe(state(second, 'session').deviceId);
	await ana.call('acceptVerification');
	await flow(second, 'ready');
	await second.call('startSas');
	const [one, two] = await Promise.all([flow(ana, 'sas'), flow(second, 'sas')]);
	expect(one.emojis).toHaveLength(7);
	expect(one.emojis).toEqual(two.emojis);
	await Promise.all([ana.call('confirmSas', true), second.call('confirmSas', true)]);
	await Promise.all([flow(ana, 'done'), flow(second, 'done')]);
	await verified(second);
	// The first device tells it the backup's key: what it couldn't read, it can.
	await second.until(`timeline:${room}`, 'before 0', 120_000);
	expect(shown(second).filter((m) => m.content.type === 'utd')).toEqual([]);
	// Keys from a backup don't prove who sent it: said quietly, never as a warning.
	expect(shown(second).some((m) => m.shield?.level === 'red')).toBe(false);
}, 240_000);

test('emoji that differ end it, and nothing is trusted', async () => {
	const other = await device('ana');
	await ana.call('dismissVerification');
	await other.call('requestVerification');
	await flow(ana, 'incoming');
	await ana.call('acceptVerification');
	await flow(other, 'ready');
	await other.call('startSas');
	await Promise.all([flow(ana, 'sas'), flow(other, 'sas')]);
	await ana.call('confirmSas', false);
	await flow(other, 'cancelled');
	expect(state(other, 'crypto').verification).toBe('unverified');
	await other.run('logout', other.dir);
}, 120_000);

test('the recovery key alone gives a new device everything, a wrong one nothing', async () => {
	recovery = await ana.call('enableRecovery');
	await ana.when(() => (state(ana, 'crypto')?.keys?.backedUp === state(ana, 'crypto')?.keys?.total ? true : undefined), 'backed up', 60_000);
	const third = await device('ana');
	await expect(third.call('recover', 'EsTc nope nope')).rejects.toThrow();
	await third.call('recover', recovery);
	await verified(third);
	await third.subscribe(`timeline:${room}`);
	await third.until(`timeline:${room}`, 'before 0', 120_000);
	// Said from here, it's read by the others, without a warning.
	await third.call('send', { roomId: room, body: 'from the third' });
	await ben.until(`timeline:${room}`, 'from the third');
	expect(shown(ben).find((m) => m.content.type === 'text' && m.content.body === 'from the third')?.shield).toBeUndefined();

	// A new recovery key: the old one opens nothing any more.
	const next = await third.call('resetRecoveryKey');
	expect(next).not.toBe(recovery);
	const fourth = await device('ana');
	await expect(fourth.call('recover', recovery)).rejects.toThrow();
	await fourth.call('recover', next);
	await verified(fourth);
}, 300_000);

test('a message whose key is late is read when it comes; the wait says why', async () => {
	let holding = true;
	const held: (() => void)[] = [];
	const link = proxyLink(HS, 0, async (url, forward) => {
		// Ben's keys to others wait; his message doesn't.
		if (holding && url.pathname.includes('/sendToDevice/')) {
			await new Promise<void>((r) => setTimeout(r, 0));
			void new Promise<void>((r) => held.push(r)).then(forward);
			return Response.json({});
		}
		return undefined;
	});
	try {
		const late = await device('ben', link.url);
		await late.call('send', { roomId: room, body: 'the key comes later' });
		const waiting = await ana.when(() => shown(ana).find((m) => m.content.type === 'utd'), 'a message without its key');
		expect(waiting.content).toMatchObject({ type: 'utd', cause: 'Unable to decrypt' });
		holding = false;
		for (const go of held.splice(0)) go();
		await ana.until(`timeline:${room}`, 'the key comes later', 60_000);
		// The same row, read.
		expect(shown(ana).find((m) => m.eventId === waiting.eventId)?.content).toMatchObject({ type: 'text', body: 'the key comes later' });
		expect((await ana.search({ term: 'comes later' })).map((h) => h.eventId)).toEqual([waiting.eventId!]);
	} finally {
		link.stop();
	}
}, 120_000);

test('two devices of one person send at once: every message arrives once, in one order for all', async () => {
	const twin = await device('ben');
	await twin.subscribe(`timeline:${room}`);
	// A device that has just signed in misses what's sent before the others hear of it: once it
	// reads the other's, they know each other, and nothing may be missed any more.
	const reads = () => shown(twin).some((m) => m.content.type === 'text' && m.content.body.startsWith('hello '));
	for (let i = 0; i < 32 && !reads(); i++) { await ben.call('send', { roomId: room, body: `hello ${i}` }); await Bun.sleep(1024); }
	expect(reads()).toBe(true);
	const before = shown(twin).filter((m) => m.content.type === 'utd').length;
	// Each device in its own order (a send answers once it's queued), both at the same time.
	await Promise.all([ben, twin].map(async (e, d) => { for (let i = 0; i < 24; i++) await e.call('send', { roomId: room, body: `twin ${d} ${i}` }); }));
	const texts = (e: Engine) => shown(e).filter((m) => !m.isLocal).flatMap((m) => (m.content.type === 'text' && m.content.body.startsWith('twin ') ? [m.content.body] : []));
	for (const [who, e] of Object.entries({ ana, ben, twin })) {
		// A timeline shows the latest: the rest is there for scrolling back.
		for (let tries = 0; tries < 128 && texts(e).length < 48; tries++) {
			await Bun.sleep(512);
			await e.call('paginate', { roomId: room, count: 60 });
		}
		// The new device can't read what was said before it: nothing since may join those.
		const all = shown(e), unread = all.filter((m) => m.content.type === 'utd').length - (e === twin ? before : 0);
		expect([who, texts(e).length, all.filter((m) => m.isLocal).length, unread > 0]).toEqual([who, 48, 0, false]);
	}
	expect(new Set(texts(ana)).size).toBe(48);
	expect(texts(ana)).toHaveLength(48);
	expect(texts(ben)).toEqual(texts(ana));
	expect(texts(twin)).toEqual(texts(ana));
	for (const d of [0, 1]) expect(texts(ana).filter((t) => t.startsWith(`twin ${d} `))).toEqual(Array.from({ length: 24 }, (_, i) => `twin ${d} ${i}`));
}, 180_000);
