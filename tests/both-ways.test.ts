// A store the app of before wrote opens in this one with all that was in it, and opens in the app of before again: the C app takes over the Swift app's, and that
// one may have to be put back. CHAT_BEFORE: the driver of the engine before (sdk/examples/driver.rs at `rebuild`).
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { buildDriver, Engine, removeStores } from './engine-driver';
import { removeHomeservers, startHomeserver } from './homeserver';

const before = process.env.CHAT_BEFORE;
const name = `chat-test-bothways-${process.pid}`;
const PASSWORD = 'bench-password';
let HS = '';
let ben: Engine;
const engines: Engine[] = [];

beforeAll(async () => {
	if (!before) return;
	const built = buildDriver();
	HS = await startHomeserver(name, { serverName: 'test.local', registrationToken: 'bench' });
	await built;
	process.env.BENCH_HS = HS;
	process.env.BENCH_SERVER_NAME = 'test.local';
	const { account } = await import('../bench/matrix.ts');
	for (const n of ['ana', 'ben', 'cleo', 'dora']) await account(n);
	ben = new Engine();
	engines.push(ben);
	await ben.signIn(HS, 'ben', PASSWORD);
}, 120_000);

afterAll(async () => {
	for (const e of engines) e.stop();
	removeStores();
	if (before) await removeHomeservers([name]);
}, 60_000);

test.skipIf(!before)('a store goes there and back, and loses nothing', async () => {
	const { account } = await import('../bench/matrix.ts');
	const [ana, him] = [await account('ana'), await account('ben')];
	const plain = await ana.createRoom({ name: 'Plain', invite: [him.userId] });
	const secret = await ana.createRoom({ name: 'Secret', invite: [him.userId], initial_state: [{ type: 'm.room.encryption', state_key: '', content: { algorithm: 'm.megolm.v1.aes-sha2' } }] });
	await him.join(plain);
	// People without a name, who come, talk and go, and one who gets a name: lines about them are in stored pages, as each engine puts them.
	const [cleo, dora] = [await account('cleo'), await account('dora')];
	for (const who of [ana, him, cleo, dora]) await who.call('PUT', `/_matrix/client/v3/profile/${encodeURIComponent(who.userId)}/displayname`, { displayname: '' }).catch(() => {});
	for (const who of [cleo, dora]) {
		await ana.call('POST', `/_matrix/client/v3/rooms/${encodeURIComponent(plain)}/invite`, { user_id: who.userId });
		await who.join(plain);
	}
	await dora.send(plain, { msgtype: 'm.text', body: 'plain and nameless' });
	await dora.call('POST', `/_matrix/client/v3/rooms/${encodeURIComponent(plain)}/leave`, {});
	await him.join(secret);
	// Enough for pages, and for the dictionary that compresses them.
	const said: string[] = ['plain and nameless'];
	for (let i = 0; i < 640; i += 16) {
		const some = Array.from({ length: 16 }, (_, k) => `plain ${String(i + k).padStart(3, '0')}`);
		for (const body of some) said.push(body), await him.send(plain, { msgtype: 'm.text', body });
	}
	let last = new Engine({ bin: before });
	engines.push(last);
	const me = await last.signIn(HS, 'ana', PASSWORD);
	await ben.until('rooms', '"Secret"');
	await ben.subscribe(`timeline:${secret}`);
	const hidden: string[] = [];
	const texts = (items: { kind?: string }[]) => items.flatMap((i) => (JSON.stringify(i).match(/"(?:body|text)":"((?:plain|hidden|out) [^"]*)"/) ?? []).slice(1));

	/** All that is in the store, looked at by whoever has it open. */
	let old: Engine | undefined;
	const look = async (e: Engine) => {
		for (const room of [plain, secret]) await e.subscribe(`timeline:${room}`);
		if (hidden.length) await e.until(`timeline:${secret}`, hidden.at(-1)!);
		const all = await e.chat(plain);
		expect(texts(all)).toEqual(said);
		// Pages the other engine made are made again: every line is there, and in this one nobody goes by their id.
		const lines = all.filter((i) => i.kind === 'event' && i.content.type !== 'text').map((i) => (i as { content: { text?: string } }).content.text ?? '');
		expect(lines.filter((l) => /cleo|dora/.test(l)).length).toBeGreaterThanOrEqual(3);
		if (e !== old) {
			for (const l of lines) expect(l).not.toMatch(/^@|:test\.local/);
			for (const i of all) if (i.kind === 'event') expect(i.senderName).toBe(i.senderId.slice(1).split(':')[0]);
		}
		expect(texts(await e.chat(secret))).toEqual(hidden);
		expect(await e.search({ term: 'plain 407', limit: 100 } as never)).toHaveLength(1);
	};

	let device = '';
	for (let turn = 0; turn < 6; turn++) {
		// Old, new, old, new…: each opens what the other closed.
		if (turn) {
			const next = new Engine({ dir: last.dir, key: last.key, ...(turn % 2 ? {} : { bin: before }) });
			engines.push(next);
			last = next;
			expect(await last.open()).toEqual({ userId: '@ana:test.local', deviceId: device });
		} else device = me.deviceId;
		old = turn % 2 ? undefined : last;
		await last.until('rooms', '"Secret"');
		// What the one before left to go out, with a file, goes out.
		if (turn) for (const what of [`out ${turn - 1}`, `file-${turn - 1}.bin`]) {
			await ben.until(`timeline:${secret}`, what, 30_000);
			await last.when(() => (JSON.stringify(last.events.findLast((x) => x.ev === 'session')?.data).includes('"syncing"') ? true : undefined), 'syncing');
		}
		if (turn) hidden.push(`out ${turn - 1}`);
		for (const body of [`hidden ${turn}a`, `hidden ${turn}b`]) {
			await last.call('send', { roomId: secret, body });
			await ben.until(`timeline:${secret}`, body);
			hidden.push(body);
		}
		await ben.call('send', { roomId: secret, body: `hidden ${turn} back` });
		hidden.push(`hidden ${turn} back`);
		await look(last);
		// Offline is what the next two are: the engine is gone before they can go.
		void last.run('call', 'send', { roomId: secret, body: `out ${turn}` }).catch(() => {});
		void last.run('sendAttachment', { roomId: secret, kind: 'file', mimetype: 'application/octet-stream', filename: `file-${turn}.bin`, localId: `f${turn}` }, '01'.repeat(4096)).catch(() => {});
		await last.when(() => (JSON.stringify(last.events.findLast((x) => x.ev === `timeline:${secret}`)?.data).includes(`file-${turn}.bin`) ? true : undefined), 'it is in the queue');
		await last.run('close');
		last.stop();
		await last.exited;
	}
}, 300_000);
