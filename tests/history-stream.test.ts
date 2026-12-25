// Every way the stream of a whole history can end, and all of the history there afterwards: the
// engine as the iPhone runs it, against vmhs with `tests/history-stream.ts` before it.
//
//   bun test tests/history-stream.test.ts
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { buildDriver, Engine, removeStores } from './engine-driver';
import { streaming, type Fault } from './history-stream';
import { removeHomeservers, startHomeserver } from './homeserver';

const name = `chat-test-stream-${process.pid}`;
const PASSWORD = 'bench-password';
const LONG = 700;
let HS = '';
let room = '';
/** Every message of the chat, as `/messages` has them, first to last. */
let said: string[] = [];

beforeAll(async () => {
	const built = buildDriver();
	const { appservice } = await import('../bench/matrix.ts');
	HS = await startHomeserver(name, { serverName: 'test.local', registrationToken: 'bench', appservice: appservice('test.local') });
	await built;
	process.env.BENCH_HS = HS;
	process.env.BENCH_SERVER_NAME = 'test.local';
	const { account } = await import('../bench/matrix.ts');
	const [ana, ben] = [await account('ana'), await account('ben')];
	room = await ana.createRoom({ name: 'Long', invite: [ben.userId] });
	await ben.join(room);
	said = Array.from({ length: LONG }, (_, i) => `message ${i}`);
	for (const body of said) await ana.send(room, { msgtype: 'm.text', body });
}, 300_000);

afterAll(async () => {
	await removeHomeservers([name]);
	removeStores();
});

/** Signs in where the stream goes wrong like this, and waits until all of it is here. */
async function read(faults: Fault[]) {
	const hs = streaming(HS, faults), e = new Engine();
	try {
		await e.signIn(hs.url, 'ben', PASSWORD);
		await e.until('rooms', '"Long"');
		await e.subscribe(`timeline:${room}`);
		const all = await e.chat(room);
		const texts = all.flatMap((i) => (i.kind === 'event' && i.content.type === 'text' ? [i.content.body] : []));
		// Each once, in order, none missing.
		expect(texts).toEqual(said);
		return hs.log;
	} finally {
		e.stop();
		hs.stop();
	}
}

test('a stream that ends well is all there is to it', async () => {
	const log = await read([]);
	console.log(log);
	expect(log.streams).toEqual(['whole']);
	expect(log.messages).toEqual([]);
}, 120_000);

test('a chat the server couldn’t look at is asked for again', async () => {
	const log = await read([{ failed: true }]);
	expect(log.streams).toEqual(['{"failed":true}', 'whole']);
}, 120_000);

test('events only other servers have come through /messages, and what’s below them in a stream again', async () => {
	const log = await read([{ elsewhere: 3 }]);
	expect(log.messages.length).toBe(1);
	expect(log.messages[0]).not.toBe('');
	expect(log.streams).toEqual(['{"elsewhere":3}', 'whole']);
}, 120_000);

test.each([429, 503])('answered %d, history comes page by page at once, without waiting', async (status) => {
	const began = Date.now();
	const log = await read([{ status }, { status }, { status }]);
	expect(log.streams).toEqual([String(status)]);
	expect(log.messages.length).toBeGreaterThan(1);
	expect(Date.now() - began).toBeLessThan(30_000);
}, 120_000);

test('a stream cut anywhere, again and again, loses nothing and says nothing twice', async () => {
	for (const cuts of [[0], [0.02], [0.1, 0.3, 0.5], [0.5, 0.5, 0.5, 0.5], [0.97], [0.999]]) {
		const log = await read(cuts.map((cut) => ({ cut })));
		console.log(cuts.join(' '), '→', log.streams.length, 'streams,', log.messages.length, 'pages');
	}
}, 240_000);
