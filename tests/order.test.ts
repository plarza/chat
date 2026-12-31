// A busy group chat stays in the server's order: others post in bursts while this device sends,
// the chat is opened and closed, and the history reader reads in the background. The engine as
// the iPhone runs it (native, core/tests/tools/driver.c) against vmhs (tests/homeserver.ts). Any
// out-of-order bug starts here: vmhs itself was ruled out on 10 December 2026.
//
//   bun test tests/order.test.ts      (needs ssh to azalab-1, or CHAT_TEST_HOST=local)
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { buildDriver, Engine, proxyLink, removeStores } from './engine-driver';
import { removeHomeservers, startHomeserver } from './homeserver';
import { account, type Client, PASSWORD, pool } from '../bench/matrix.ts';

const name = `chat-test-order-${process.pid}`;

let HS = '';
const engines: Engine[] = [];

beforeAll(async () => {
	const built = buildDriver();
	HS = await startHomeserver(name, { serverName: 'test.local', registrationToken: 'bench' });
	await built;
	process.env.BENCH_HS = HS;
	process.env.BENCH_SERVER_NAME = 'test.local';
}, 900_000);

afterAll(async () => {
	for (const e of engines) e.stop();
	await removeHomeservers([name]);
	removeStores();
});

/** Read independently of sync, including messages with identical text. */
async function serverOrder(c: Client, room: string) {
	type Page = { chunk: { type: string; event_id: string; content: { body?: string } }[]; end?: string };
	const out: { id: string; body: string }[] = [];
	let from: string | undefined;
	for (;;) {
		const page: Page = await c.call('GET', `/_matrix/client/v3/rooms/${encodeURIComponent(room)}/messages?dir=b&limit=100${from ? `&from=${encodeURIComponent(from)}` : ''}`);
		for (const e of page.chunk) {
			if (e.type !== 'm.room.message') continue;
			if (typeof e.content.body !== 'string') throw new Error(`Missing text on ${e.event_id}`);
			out.push({ id: e.event_id, body: e.content.body });
		}
		if (!page.end || page.chunk.length === 0) break;
		if (page.end === from) throw new Error('Server repeated the history token');
		from = page.end;
	}
	return out.reverse();
}

function synced(e: Engine, topic: string, txn: string) {
	return e.when(() => e.timeline(topic).items.find((i) => i.kind === 'event' && i.txnId === txn && !i.isLocal), 'send back from sync');
}

test('closing after sync but before the send response retries only the waiting message', async () => {
	const me = await account('jo');
	const roomId = await me.createRoom({ name: 'Restart' });
	const topic = `timeline:${roomId}`;
	const sent: string[] = [];
	const queued = Promise.withResolvers<void>();
	const release = Promise.withResolvers<void>();
	const link = proxyLink(HS, 0, async (url, forward) => {
		if (!url.pathname.includes('/send/m.room.message/')) return;
		sent.push(url.pathname.split('/').at(-1)!);
		if (sent.length !== 1) return;
		// Let vmhs see the first send only after both are queued. Hold its answer until close.
		await queued.promise;
		const res = await forward();
		await release.promise;
		return res;
	});
	const e = new Engine();
	try {
		await e.signIn(link.url, 'jo', PASSWORD);
		await e.until('rooms', 'Restart');
		await e.subscribe(topic);
		const first: string = await e.call('send', { roomId, body: 'ok' });
		const next: string = await e.call('send', { roomId, body: 'ok' });
		queued.resolve();
		await synced(e, topic, first);
		await e.run('close');
		release.resolve();
		expect(sent).toEqual([first]);
		e.events.length = 0;
		await e.open();
		await e.subscribe(topic);
		await synced(e, topic, next);
		expect(sent).toEqual([first, next]);
	} finally {
		queued.resolve();
		release.resolve();
		e.stop();
		link.stop();
	}
}, 90_000);

test('a cancelled queued send cannot reappear after the engine closes', async () => {
	const me = await account('cancel');
	const roomId = await me.createRoom({ name: 'Undo' });
	const topic = `timeline:${roomId}`;
	const blocked = Promise.withResolvers<void>();
	const release = Promise.withResolvers<void>();
	let first = true;
	const link = proxyLink(HS, 0, async (url) => {
		if (!first || !url.pathname.includes('/send/m.room.message/')) return;
		first = false;
		blocked.resolve();
		await release.promise;
		return new Response('', { status: 503 });
	});
	const e = new Engine();
	try {
		await e.signIn(link.url, 'cancel', PASSWORD);
		await e.until('rooms', 'Undo');
		await e.subscribe(topic);
		await e.call('send', { roomId, body: 'first' });
		await blocked.promise;
		const discarded = await e.call('send', { roomId, body: 'discarded' });
		const last = await e.call('send', { roomId, body: 'last' });
		await e.call('redact', { roomId, itemId: 'txn:' + discarded });
		expect(JSON.stringify(e.timeline(topic))).not.toContain('discarded');
		await e.run('close');
		release.resolve();
		e.events.length = 0;
		await e.open();
		await e.subscribe(topic);
		await synced(e, topic, last);
		expect((await serverOrder(me, roomId)).map((row) => row.body)).toEqual(['first', 'last']);
	} finally {
		release.resolve();
		e.stop();
		link.stop();
	}
}, 65_536);

test('a film goes out while it is still being made, sealed in an encrypted chat', async () => {
	const me = await account('grows');
	const bytes = new Uint8Array(1 << 19).map((_, i) => (i * 31) ^ (i >> 7));
	let begun = 0;
	const link = proxyLink(HS, 0, async (url) => { if (url.pathname === '/_matrix/media/v3/upload') begun ||= performance.now(); return undefined; });
	const e = new Engine();
	try {
		await e.signIn(link.url, 'grows', PASSWORD);
		for (const encrypted of [false, true]) {
			const roomId = await me.createRoom({ name: `Grows ${encrypted}`, ...(encrypted ? { initial_state: [{ type: 'm.room.encryption', state_key: '', content: { algorithm: 'm.megolm.v1.aes-sha2' } }] } : {}) }), topic = `timeline:${roomId}`;
			await e.until('rooms', `Grows ${encrypted}`), await e.subscribe(topic), (begun = 0);
			const since = performance.now();
			await e.run('sendAttachment', { roomId, localId: `film-${encrypted}`, filename: 'film.mp4', mimetype: 'video/mp4', kind: 'video' }, Buffer.from(bytes).toString('hex'), null, 64);
			const row = () => e.timeline(topic).items.find((i: any) => i.kind === 'event' && !i.isLocal && i.content.type === 'media' && i.content.filename === 'film.mp4') as any;
			for (let i = 0; !row() && i < 512; i++) await Bun.sleep(32);
			expect(begun - since).toBeLessThan(16 * 64);                                   // before the last of it was made
			const got = await e.run('media', row().content.media.source) as any;
			expect(got).toMatchObject({ bytes: bytes.length, sha256: new Bun.CryptoHasher('sha256').update(bytes).digest('hex') });
			expect(row().content.media.size).toBe(bytes.length);
		}
	} finally { e.stop(), link.stop(); }
}, 65_536);

test('discarding an in-progress file removes the upload before reopening the store', async () => {
	const me = await account('dropfile');
	const roomId = await me.createRoom({ name: 'Discard' });
	const topic = `timeline:${roomId}`;
	const started = Promise.withResolvers<void>();
	const release = Promise.withResolvers<void>();
	let uploads = 0;
	const link = proxyLink(HS, 0, async (url) => {
		if (url.pathname !== '/_matrix/media/v3/upload') return;
		if (++uploads !== 1) return;
		started.resolve();
		await release.promise;
		return Response.json({ content_uri: 'mxc://test.local/discarded' });
	});
	const e = new Engine();
	try {
		await e.signIn(link.url, 'dropfile', PASSWORD);
		await e.until('rooms', 'Discard');
		await e.subscribe(topic);
		await e.run('sendAttachment', {
			roomId, localId: 'drop', filename: 'discard.txt', mimetype: 'text/plain', kind: 'file'
		}, Buffer.from('drop me').toString('hex'));
		await started.promise;
		const file = e.timeline(topic).items.find((i) => i.kind === 'event' && i.isLocal);
		if (!file) throw new Error('Missing local file');
		await e.call('redact', { roomId, itemId: file.id });
		expect(e.timeline(topic).items.some((row) => row.id === file.id)).toBe(false);
		await e.run('close');
		release.resolve();
		e.events.length = 0;
		await e.open();
		await e.subscribe(topic);
		const txn = await e.call('send', { roomId, body: 'after' });
		await synced(e, topic, txn);
		expect(uploads).toBe(1);
		expect((await serverOrder(me, roomId)).map((row) => row.body)).toEqual(['after']);
	} finally {
		release.resolve();
		e.stop();
		link.stop();
	}
}, 65_536);

test('a busy group chat shows in the order the server has it, sent here or anywhere, open or closed', async () => {
	const [me, jakob, merlin] = [await account('aiden'), await account('jakob'), await account('merlin')];
	const group = await jakob.createRoom({ name: 'Group', invite: [me.userId, merlin.userId] });
	await me.join(group);
	await merlin.join(group);
	// Give the background reader other chats to download.
	for (const n of [0, 1]) {
		const other = await jakob.createRoom({ name: `Other ${n}`, invite: [me.userId] });
		await me.join(other);
		await pool(Array.from({ length: 700 }), 4, (_, i) => jakob.send(other, { msgtype: 'm.text', body: `other ${n} ${i}` }));
	}
	const earlier = 200;
	for (let i = 0; i < earlier; i++) await (i % 3 ? jakob : merlin).send(group, { msgtype: 'm.text', body: `earlier ${i}` });

	const e = new Engine();
	engines.push(e);
	await e.signIn(HS, 'aiden', PASSWORD);
	await e.until('rooms', `earlier ${earlier - 1}`);
	const topic = `timeline:${group}`;
	let sent = earlier;
	// Each round overlaps a local send with other senders. vmhs decides their order.
	const talk = async (rounds: number) => {
		for (let r = 0; r < rounds; r++) {
			const batch = [
				jakob.send(group, { msgtype: 'm.text', body: `question ${r}` }),
				e.call('send', { roomId: group, body: 'ok' })
			];
			if (r % 4 === 0) for (let k = 0; k < 3; k++) batch.push(merlin.send(group, { msgtype: 'm.text', body: 'ok' }));
			await Promise.all(batch);
			sent += batch.length;
		}
	};
	await e.subscribe(topic);
	await talk(30);
	// Keep talking while the timeline is closed.
	await e.unsubscribe(topic);
	await talk(20);
	await e.subscribe(topic);
	await talk(30);
	// Local sends queue in order. Wait for sync to replace the final echo with its server copy.
	const checkHistory = async (last: string, count: number) => {
		await synced(e, topic, last);
		const server = await serverOrder(jakob, group);
		expect(server).toHaveLength(count);
		expect(new Set(server.map((m) => m.id)).size).toBe(server.length);

		// All of it, in the server's order.
		const shown = (await e.chat(group)).flatMap((i) => (i.kind === 'event' && i.content.type === 'text' ? [{ id: i.eventId, body: i.content.body }] : []));
		expect(shown).toEqual(server);
	};
	await checkHistory(await e.call('send', { roomId: group, body: 'ok' }), sent + 1);

	// Close with one more message queued. Its transaction must arrive exactly once.
	const queued: string = await e.call('send', { roomId: group, body: 'ok' });
	await e.run('close');
	e.events.length = 0;
	await e.open();
	await e.subscribe(topic);
	await checkHistory(queued, sent + 2);
}, 1_800_000);
