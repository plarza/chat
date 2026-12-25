// Every chat's whole history on the device, and search across it, end to end: the engine as the
// iPhone runs it (native, through sdk/src/ffi.rs) against matrix.aza.network's homeserver (vmhs on
// azalab-1, by tests/homeserver.ts).
//
//   bun test tests/history.test.ts      (needs ssh to azalab-1, and Rust)
//
// A long chat is read back to its first message, a page at a time; an encrypted chat's history is
// read on a new device, its keys from the key backup; edits and redactions count; the store
// compresses what it holds and still reads it; and it answers searches with the network gone.
import type { ApiArg, MessageHit as Hit, TItem } from '../src/lib/protocol.ts';
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { buildDriver, Engine, proxyLink, removeStores } from './engine-driver';
import { removeHomeservers, startHomeserver } from './homeserver';

const name = `chat-test-history-${process.pid}`;
const PASSWORD = 'bench-password';
/** Four of the engine's pages (500 events), and enough to train the store's dictionary. */
const LONG = 2100;

let HS = '';
let longId = '';
let secretId = '';
const engines: Engine[] = [];

const pad = (i: number) => String(i).padStart(4, '0');

beforeAll(async () => {
	const built = buildDriver();
	const { appservice } = await import('../bench/matrix.ts');
	HS = await startHomeserver(name, { serverName: 'test.local', registrationToken: 'bench', appservice: appservice('test.local') });
	await built;
	process.env.BENCH_HS = HS;
	process.env.BENCH_SERVER_NAME = 'test.local';
	const { account } = await import('../bench/matrix.ts');
	const [ana, ben] = [await account('ana'), await account('ben')];

	// A long chat: its first message edited, one taken back, and one with accents.
	longId = await ana.createRoom({ name: 'Long', invite: [ben.userId] });
	await ben.join(longId);
	const first = await ana.send(longId, { msgtype: 'm.text', body: `message ${pad(0)} the very first` });
	let gone = '';
	for (let i = 1; i < LONG; i++) {
		const id = await ana.send(longId, { msgtype: 'm.text', body: i === 600 ? 'Crème brûlée at the café' : `message ${pad(i)}` });
		if (i === 300) gone = id;
	}
	await ana.send(longId, { msgtype: 'm.text', body: '* rewritten opener', 'm.new_content': { msgtype: 'm.text', body: 'rewritten opener' }, 'm.relates_to': { rel_type: 'm.replace', event_id: first } });
	await ana.redact(longId, gone);

	secretId = await ana.createRoom({
		name: 'Secret',
		invite: [ben.userId],
		initial_state: [{ type: 'm.room.encryption', state_key: '', content: { algorithm: 'm.megolm.v1.aes-sha2' } }]
	});
	await ben.join(secretId);
}, 900_000);

afterAll(async () => {
	for (const e of engines) e.stop();
	await removeHomeservers([name]);
	if (process.env.KEEP_STORES) console.log(`stores kept: ${engines.map((e) => `${e.dir} ${e.key}`).join(', ')}`);
	else removeStores();
});

const search = (e: Engine, term: string, more: Omit<ApiArg<'searchPage'>, 'term'> = {}) => e.search({ term, ...more }) as Promise<Hit[]>;

async function pages(e: Engine, term: string, room: string, limit: number) {
	let all: Hit[] = [];
	for (;;) {
		const before = all.at(-1)?.cursor;
		const page = await search(e, term, { roomIds: [room], limit, before, showing: all.length });
		if (!page.length) return all;
		all = before ? all.concat(page) : page;
	}
}

/** Waits until a search finds something. */
async function found(e: Engine, term: string, more: Omit<ApiArg<'searchPage'>, 'term'> = {}, ms = 120_000): Promise<Hit[]> {
	for (const until = Date.now() + ms; Date.now() < until; await Bun.sleep(500)) {
		const hits = await search(e, term, more);
		if (hits.length) return hits;
	}
	throw new Error(`nothing found for ${term} in ${ms} ms`);
}

/** The last snapshot on a topic. */
const snapshot = (e: Engine, topic: string) => e.events.findLast((ev) => ev.ev === topic)?.data as any;

let recoveryKey = '';

test("a long chat is read back to its first message, and search finds anything in it", async () => {
	const ben = new Engine();
	engines.push(ben);
	await ben.signIn(HS, 'ben', PASSWORD);
	await ben.until('rooms', '"Long"');

	// Its first message, three pages back, by what its edit says now (not what it said before).
	const opener = await search(ben, 'rewritten opener', { roomIds: [longId] });
	expect(opener).toHaveLength(1);
	expect(await search(ben, 'very first')).toHaveLength(0);
	// Taken back: not there. Any part of a word, accents and case aside.
	expect(await search(ben, `message ${pad(300)}`)).toHaveLength(0);
	expect((await search(ben, 'creme brulee'))[0]?.text).toBe('Crème brûlée at the café');
	expect(await search(ben, 'BRÛL')).toHaveLength(1);
	// Shorter than the index's trigrams: still found.
	expect((await search(ben, 'é', { roomIds: [longId] })).length).toBeGreaterThan(0);

	// Every message, newest first, a page at a time.
	const all = await pages(ben, 'message', longId, 400);
	// Every "message NNNN" but the one taken back (the first now says something else).
	expect(all.filter((h) => h.text.startsWith('message ')).length).toBe(LONG - 3);
	for (let i = 1; i < all.length; i++) expect(all[i].ts).toBeLessThanOrEqual(all[i - 1].ts);

	recoveryKey = await ben.call('enableRecovery');
	expect(recoveryKey.length).toBeGreaterThan(20);
}, 300_000);

test("on a new device, an encrypted chat's history is read with keys from the backup", async () => {
	const [ana, ben] = [new Engine(), engines[0]];
	engines.push(ana);
	await ana.signIn(HS, 'ana', PASSWORD);
	await ana.until('rooms', '"Secret"');
	await ana.subscribe(`timeline:${secretId}`);
	for (let i = 0; i < 30; i++) await ana.call('send', { roomId: secretId, body: `secret number ${pad(i)}` });
	// Ana's local echoes appear before upload. Start recovery only after
	// Ben can read the last message in the queue and has backed up its keys.
	await found(ben, `secret number ${pad(29)}`, { roomIds: [secretId] });
	await ben.when(() => { const k = snapshot(ben, 'crypto')?.keys; return k?.total > 0 && k.backedUp === k.total ? k : undefined; }, 'every key backed up', 120_000);

	const fresh = new Engine();
	engines.push(fresh);
	await fresh.signIn(HS, 'ben', PASSWORD);
	await fresh.until('rooms', '"Secret"');
	await fresh.call('recover', recoveryKey);
	const hits = await search(fresh, `secret number ${pad(0)}`);
	expect(hits[0].roomId).toBe(secretId);
	expect((await search(fresh, 'secret number', { roomIds: [secretId], limit: 100 })).length).toBe(30);
}, 300_000);

test('the store compresses what it holds, and reopened, answers searches at once and reads its compressed events', async () => {
	const ben = engines[0];
	// A dictionary trained once the history is in, and every row before it compressed again.
	const { statSync } = await import('node:fs');
	const size = () => statSync(`${ben.dir}/chat.db`).size + (statSync(`${ben.dir}/chat.db-wal`, { throwIfNoEntry: false })?.size ?? 0);
	// Every event of every chat, its search index too, in a few hundred bytes an event (once
	// closed, its write-ahead log folded in).
	const events = LONG + 60;
	await ben.when(() => (snapshot(ben, 'history')?.reading === false ? true : undefined), 'done reading', 120_000);
	await ben.run('close');
	const now = size();
	console.log(`store: ${(now / 1e6).toFixed(2)} MB, ${Math.round(now / events)} bytes an event`);
	// And once for a new account, the pages its first 2,000 messages lay in before there was a
	// dictionary: compressed where they are, they stay half empty (asked of aza-store: `pack`).
	expect(now).toBeLessThan(events * 450 + 1_400_000);

	await ben.open();
	const t = performance.now();
	const hits = await search(ben, 'creme');
	expect(hits).toHaveLength(1);
	expect(performance.now() - t).toBeLessThan(500);
	// The chat's events, from compressed rows: back to the café, 1500 messages up.
	await ben.until('rooms', '"Long"');
	await ben.subscribe(`timeline:${longId}`);
	for (let i = 0; i < 20 && !ben.events.some((e) => e.ev === `timeline:${longId}` && JSON.stringify(e.data).includes('Crème brûlée')); i++) await ben.call('paginate', { roomId: longId, count: 100 });
	await ben.until(`timeline:${longId}`, 'Crème brûlée at the café', 30_000);
}, 180_000);

test('a page of older history can arrive between two search results', async () => {
	const { account, Client, AS_TOKEN } = await import('../bench/matrix.ts');
	const user = await account('ties');
	const room = await user.createRoom({ name: 'Ties' });
	const service = new Client('@showcase:test.local', AS_TOKEN);
	const ids = new Set<string>();
	for (let i = 0; i < 101; i++) {
		const url = `/_matrix/client/v3/rooms/${encodeURIComponent(room)}/send/m.room.message/${i}?user_id=${encodeURIComponent(user.userId)}&ts=1796989200000`;
		ids.add((await service.call('PUT', url, { msgtype: 'm.text', body: 'okay' })).event_id);
	}
	const gate = Promise.withResolvers<void>();
	const link = proxyLink(HS, 0, async (url) => {
		if (url.pathname.endsWith('/messages')) await gate.promise;
		return undefined;
	});
	const e = new Engine();
	engines.push(e);
	try {
		await e.signIn(link.url, 'ties', PASSWORD);
		await e.until('rooms', '"Ties"');
		// A local read must finish even with /messages completely stalled.
		// Previewing the room must neither subscribe nor publish a live frame.
		const preview: TItem[] = await e.call('roomPreview', room);
		expect(preview.some((item) => item.kind === 'event')).toBe(true);
		expect(snapshot(e, 'timeline:' + room)).toBeUndefined();
		const cold = await e.call('searchPage', { term: 'absent', roomIds: [room] });
		expect(cold).toEqual({ hits: [], pending: true, more: true });
		const first = await e.call('searchPage', { term: 'okay', roomIds: [room] });
		expect(first.pending).toBe(true);
		expect(first.hits.length).toBeGreaterThan(0);
		expect(first.hits.at(-1)?.cursor).toBeUndefined();
		const initial = await search(e, 'okay', { roomIds: [room] });
		expect(initial.length).toBeGreaterThan(0);
		expect(initial.length).toBeLessThan(101);
		expect(initial.at(-1)?.cursor).toBeUndefined();
		gate.resolve();
		let page = first;
		for (let i = 0; page.pending && i < 10; i++) {
			page = await e.call('searchPage', { term: 'okay', roomIds: [room], showing: first.hits.length, advance: true, limit: 50 });
		}
		expect(page.pending).toBe(false);
		expect(page.more).toBe(true);
		const rest = await e.call('searchPage', { term: 'okay', roomIds: [room], before: page.hits.at(-1)?.cursor });
		expect(rest.more).toBe(false);
		expect(new Set([...page.hits, ...rest.hits].map((h) => h.eventId))).toEqual(ids);
		for (const term of ['okay', 'ok']) {
			const all = await pages(e, term, room, 50);
			expect(all.length).toBe(101);
			expect(new Set(all.map(h => h.eventId))).toEqual(ids);
		}
	} finally {
		gate.resolve();
		link.stop();
	}
}, 120_000);
