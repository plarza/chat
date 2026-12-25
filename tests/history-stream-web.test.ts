// The stream of a whole history going wrong in every way, in the web app: its engine as wasm, in
// a browser, reading the stream with fetch. What each fault is and does: tests/history-stream.ts.
//
//   bun test tests/history-stream-web.test.ts      (needs the web engine: `cargo xtask web`)
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { streaming, type Fault } from './history-stream';
import { removeHomeservers, startHomeserver } from './homeserver';
import { browser, serve } from './support';

const name = `chat-test-stream-web-${process.pid}`;
const LONG = 700;
let HS = '';
/** What goes wrong next, and what was asked: one server for all, as the app is built for one. */
const faults: Fault[] = [];
let hs: ReturnType<typeof streaming>;
let room = '';
const said = Array.from({ length: LONG }, (_, i) => `message ${i}`);

beforeAll(async () => {
	HS = await startHomeserver(name, { serverName: 'test.local', registrationToken: 'bench' });
	process.env.BENCH_HS = HS;
	process.env.BENCH_SERVER_NAME = 'test.local';
	const { account } = await import('../bench/matrix.ts');
	const [ana, ben] = [await account('ana'), await account('ben')];
	room = await ana.createRoom({ name: 'Long', invite: [ben.userId] });
	await ben.join(room);
	for (const body of said) await ana.send(room, { msgtype: 'm.text', body });
	hs = streaming(HS, faults);
}, 600_000);
const APP = serve(() => ({ VITE_HOMESERVER: hs.url }));

afterAll(async () => {
	hs.stop();
	await removeHomeservers([name]);
});

/** Signs in on a browser that never was here, through a server where the stream goes wrong like this. */
async function read(now: Fault[]) {
	faults.splice(0, faults.length, ...now);
	hs.log.streams = [];
	hs.log.messages = [];
	const context = await browser.newContext({ viewport: { width: 1280, height: 820 } });
	context.on('weberror', (e) => console.error(`[page] ${e.error().stack ?? e.error().message}`));
	try {
		const page = await context.newPage();
		await page.goto(APP);
		await page.click('button:has-text("Continue")');
		await page.fill('input[autocomplete=username]', 'ben');
		await page.fill('input[autocomplete=current-password]', 'bench-password');
		await page.press('input[autocomplete=current-password]', 'Enter');
		await page.locator('aside [data-room-key] button.row', { hasText: 'Long' }).first().waitFor({ timeout: 60_000 });
		const texts = await page.evaluate(async (room) => {
			const { sdk, subscribe } = await import('/src/lib/client/bridge.ts' as string);
			const state: any = await new Promise((ok) => subscribe(`timeline:${room}`, (s: any) => s.whole && ok(s)));
			const table = state.live ? await sdk.pageTable({ roomId: room, below: state.live }) : [];
			const pages = table.length ? await sdk.pages({ roomId: room, at: table.map((p: any) => p.id) }) : [];
			return [...pages.flatMap((p: any) => p.items), ...state.items].flatMap((i: any) => (i.kind === 'event' && i.content.type === 'text' ? [i.content.body] : []));
		}, room);
		expect(texts).toEqual(said);
		return structuredClone(hs.log);
	} finally {
		await context.close();
	}
}

test('a chat that failed, a gap other servers fill, and too many streams', async () => {
	expect((await read([{ failed: true }])).streams).toEqual(['{"failed":true}', 'whole']);
	const gap = await read([{ elsewhere: 3 }]);
	expect(gap.streams).toEqual(['{"elsewhere":3}', 'whole']);
	expect(gap.messages.length).toBeGreaterThan(0);
	for (const status of [429, 503]) expect((await read([{ status }])).streams).toEqual([String(status)]);
}, 240_000);

test('a stream cut anywhere loses nothing and says nothing twice', async () => {
	for (const cuts of [[0], [0.1, 0.3, 0.5], [0.97], [0.999]]) await read(cuts.map((cut) => ({ cut })));
}, 240_000);
