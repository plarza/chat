// The update from the app before this one (version 2, or the commit in CHAT_OLD): a real store of its engine, made with that
// engine against a real homeserver, opened by this one. Nobody is signed out, no key is lost, and
// no message is missing, doubled or out of order, wherever the update is stopped.
//
//   tests/remote.sh update      (CHAT_OLD_DRIVER=<version 2's driver>, or sdk/.old is built)
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { cpSync, existsSync, mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { buildDriver, buildOldDriver, Engine, oldEngine, proxyLink, removeStores, VERSION_2, type RoomList } from './engine-driver';
import type { TEvent, TimelineState } from '../src/lib/protocol.ts';
import { removeHomeservers, startHomeserver } from './homeserver';

const name = `chat-test-update-${process.pid}`;
const PASSWORD = 'bench-password';
const LONG = 1500;
const engines: { stop(): void }[] = [];
const copies: string[] = [];

/** The link between the phone and the server: what it lets through. */
let blocked: 'none' | 'sends' | 'all' = 'none';
let link: ReturnType<typeof proxyLink>;
let HS = '';
let secret = '';
let long = '';
let bot: import('../bench/matrix.ts').Client;
let recovery = '';
let old: Engine;
let before: { deviceId: string; total: number };
let ben: Engine;

const file = crypto.getRandomValues(new Uint8Array(70_000));
const bodies = (s: TimelineState) => s.items.flatMap((i) => (i.kind === 'event' && i.content.type === 'text' ? [i.content.body] : []));
const shown = (e: Engine, topic: string) => e.events.findLast((ev) => ev.ev === topic)?.data as TimelineState;

beforeAll(async () => {
	const { appservice, account } = await import('../bench/matrix.ts');
	const [server] = await Promise.all([
		startHomeserver(name, { serverName: 'test.local', registrationToken: 'bench', appservice: appservice('test.local') }),
		buildDriver().then(buildOldDriver)
	]);
	HS = server;
	process.env.BENCH_HS = HS;
	process.env.BENCH_SERVER_NAME = 'test.local';
	link = proxyLink(HS, 0, async (url) => {
		const send = /\/(send|sendToDevice)\//.test(url.pathname) || url.pathname.includes('/upload');
		if (blocked === 'all' || (blocked === 'sends' && send)) return new Response('{"errcode":"M_UNKNOWN","error":"no link"}', { status: 503 });
		return undefined;
	});
	const ana = await account('ana');
	bot = await account('ben');
	long = await ana.createRoom({ name: 'Long', invite: [bot.userId] });
	await bot.join(long);
	for (let i = 0; i < LONG; i++) await bot.send(long, { msgtype: 'm.text', body: `long ${i}` });
	secret = await ana.createRoom({ name: 'Secret', invite: [bot.userId], initial_state: [{ type: 'm.room.encryption', state_key: '', content: { algorithm: 'm.megolm.v1.aes-sha2' } }] });
	await bot.join(secret);

	// The old app: signed in, everything read in, recovery set up, a chat with someone.
	ben = new Engine();
	engines.push(ben);
	await ben.signIn(HS, 'ben', PASSWORD);
	await ben.until('rooms', '"Secret"');
	await ben.subscribe(`timeline:${secret}`);
	old = oldEngine();
	engines.push(old);
	const who = await old.signIn(link.url, 'ana', PASSWORD);
	await old.until('rooms', '"Secret"');
	await old.subscribe(`timeline:${secret}`);
	for (let i = 0; i < 20; i++) {
		await old.call('send', { roomId: secret, body: `ana ${i}` });
		await ben.until(`timeline:${secret}`, `ana ${i}"`);
		await ben.call('send', { roomId: secret, body: `ben ${i}` });
		await old.until(`timeline:${secret}`, `ben ${i}"`);
	}
	recovery = await old.call('enableRecovery');
	for (let hits = 0; hits < LONG; ) {
		const page = await old.call('searchPage', { term: 'long', roomIds: [long], limit: LONG, advance: true });
		hits = page.hits.length;
	}
	const crypto = await old.when(() => {
		const c = old.events.findLast((e) => e.ev === 'crypto')?.data as any;
		// (It can go on asking to be verified: it never reads its own signature back.)
		return c?.recovery === 'enabled' && c.keys?.total > 0 && c.keys.backedUp === c.keys.total ? c : undefined;
	}, 'verified and backed up', 120_000);
	before = { deviceId: who.deviceId, total: crypto.keys.total };

	// The link goes, with messages and a file still to be sent.
	blocked = 'sends';
	for (let i = 0; i < 3; i++) await old.call('send', { roomId: secret, body: `waiting ${i}` });
	await old.run('sendAttachment', { roomId: secret, localId: 'waiting-file', filename: 'note.bin', mimetype: 'application/octet-stream', kind: 'file' }, file.toHex());
	await old.call('send', { roomId: secret, body: 'after the file' });
	await Bun.sleep(500);
	await old.run('close');
	old.stop();
	blocked = 'all';
	// Said while the app was closed, in a session it hasn't seen.
	await ben.call('send', { roomId: secret, body: 'while you were away' });
	await ben.until(`timeline:${secret}`, 'while you were away');
}, 900_000);

afterAll(async () => {
	for (const e of engines) e.stop();
	link?.stop();
	for (const d of copies) rmSync(d, { recursive: true, force: true });
	await removeHomeservers([name]);
	removeStores();
});

function copy() {
	const dir = mkdtempSync(join(tmpdir(), 'chat-update-'));
	cpSync(old.dir, dir, { recursive: true });
	copies.push(dir);
	return dir;
}

/** What a search finds once it no longer says that history is still coming in. */
async function found(e: Engine, term: string, roomId: string) {
	for (let advance = false; ; advance = true) {
		const page = await e.call('searchPage', { term, roomIds: [roomId], limit: LONG + 9, advance });
		if (!page.pending) return page.hits.map((h) => h.text);
	}
}

/** Everything the old app had, offline: signed in, each chat whole and in order, the queue as it was. */
async function check(e: Engine) {
	const rooms = await e.when(() => (e.events.findLast((x) => x.ev === 'rooms')?.data as RoomList | undefined), 'the chats', 5_000);
	expect(rooms.rooms.map((r) => r.name).sort()).toEqual(['Long', 'Secret']);
	await e.subscribe(`timeline:${secret}`);
	const all = bodies(shown(e, `timeline:${secret}`));
	expect(all.slice(-24)).toEqual([...Array.from({ length: 20 }, (_, i) => [`ana ${i}`, `ben ${i}`]).flat(), 'waiting 0', 'waiting 1', 'waiting 2', 'after the file'].slice(-24));
	expect(await found(e, 'long', long)).toEqual(Array.from({ length: LONG }, (_, i) => `long ${LONG - 1 - i}`));
	expect(await found(e, 'en 1', secret)).toContain('ben 1');
}

test('killed at any moment, it carries on where it was and has everything', async () => {
	for (let round = 0; round < 4; round++) {
		const dir = copy();
		// Killed twice, at moments that differ, then left to finish.
		for (let kill = 0; kill < 2; kill++) {
			const e = new Engine({ dir, key: old.key });
			void e.open().catch(() => {});
			await Bun.sleep(5 + ((round * 37 + kill * 61) % 400));
			e.kill();
			await e.exited;
		}
		const e = new Engine({ dir, key: old.key });
		engines.push(e);
		const who = await e.open();
		expect(who.deviceId).toBe(before.deviceId);
		await check(e);
		await e.when(() => (existsSync(join(dir, 'store.sqlite3')) ? undefined : true), 'the old store gone', 30_000).catch(async () => {
			// Nothing on screen says so: looked at once more.
			expect(existsSync(join(dir, 'store.sqlite3'))).toBe(false);
		});
		await e.run('close');
		e.stop();
		rmSync(dir, { recursive: true, force: true });
	}
}, 600_000);

test('a notification that comes first opens its message and leaves the update to the app', async () => {
	blocked = 'none';
	const id = await bot.call<{ chunk: { event_id: string }[] }>('GET', `/_matrix/client/v3/rooms/${encodeURIComponent(secret)}/messages?dir=b&limit=1`).then((r) => r.chunk[0].event_id);
	const look = new Engine({ dir: old.dir, key: old.key });
	engines.push(look);
	await look.run('open', look.dir, look.key, false);
	const n = await look.call('notification', { roomId: secret, eventId: id });
	expect(n).toMatchObject({ text: 'while you were away', decrypted: true, roomName: 'Secret' });
	await look.run('close');
	look.stop();
	if (VERSION_2) expect(existsSync(join(old.dir, 'store.sqlite3'))).toBe(true);
}, 60_000);

test('the same device goes on: keys, backup and the queue, each message once', async () => {
	const e = new Engine({ dir: old.dir, key: old.key });
	engines.push(e);
	const who = await e.open();
	expect(who).toMatchObject({ userId: '@ana:test.local', deviceId: before.deviceId });
	const topic = `timeline:${secret}`;
	await e.subscribe(topic);
	const crypto = await e.when(() => {
		const c = e.events.findLast((x) => x.ev === 'crypto')?.data as any;
		return c?.verification === 'verified' ? c : undefined;
	}, 'still verified', 60_000);
	expect(crypto).toMatchObject({ recovery: 'enabled', backup: 'enabled' });
	expect(crypto.keys.total).toBeGreaterThanOrEqual(before.total);

	// What waited goes out, once and in order, and the file is whole.
	await ben.until(topic, 'after the file', 90_000);
	await e.call('send', { roomId: secret, body: 'updated' });
	await ben.until(topic, '"updated"');
	await ben.call('send', { roomId: secret, body: 'good' });
	await e.until(topic, '"good"');
	const tail = ['ben 19', 'while you were away', 'waiting 0', 'waiting 1', 'waiting 2', 'note.bin', 'after the file', 'updated', 'good'];
	const said = (s: TimelineState) => s.items.flatMap((i) => (i.kind !== 'event' || i.isLocal ? [] : i.content.type === 'text' ? [i.content.body] : i.content.type === 'media' ? [i.content.filename] : []));
	await e.when(() => (said(shown(e, topic)).at(-1) === 'good' && said(shown(e, topic)).includes('updated') ? true : undefined), 'everything back from the server');
	expect(said(shown(e, topic)).slice(-tail.length)).toEqual(tail);
	await ben.when(() => said(shown(ben, topic)).at(-1) === 'good' || undefined, 'its own message back from the server');
	expect(said(shown(ben, topic)).slice(-tail.length)).toEqual(tail);
	const media = (shown(ben, topic).items.find((i) => i.kind === 'event' && i.content.type === 'media') as TEvent).content;
	if (media.type !== 'media') throw new Error('not a file');
	expect((await ben.run('media', media.media.source)).bytes).toBe(file.length);

	// Its keys still open the backup on a new device.
	const fresh = new Engine();
	engines.push(fresh);
	await fresh.signIn(HS, 'ana', PASSWORD);
	await fresh.until('rooms', '"Secret"');
	await fresh.call('recover', recovery);
	expect(await found(fresh, 'ben 0', secret)).toContain('ben 0');
}, 300_000);
