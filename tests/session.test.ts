// Signing in for real, end to end: the app against matrix.aza.network's homeserver (vmhs, run on
// azalab-1 by tests/homeserver.ts), in Chrome.
//
//   bun test tests/session.test.ts      (needs ssh to azalab-1, and Chrome or Playwright's Chromium)
//
// Tabs share one client, a reload restores the session, and another version's client (as after a
// deploy) waits for the store until the tabs on this one have reloaded and gone: two clients on
// one store corrupt it.
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { removeHomeservers, startHomeserver } from './homeserver';
import { browser, page, serve } from './support';

const PORT = 5397;
const APP = `http://localhost:${PORT}/`;
const name = `chat-test-session-${process.pid}`;

let HS = '';
let tester: Awaited<ReturnType<typeof import('../bench/matrix.ts').account>>;
let roomId = '';
beforeAll(async () => {
	HS = await startHomeserver(name, { serverName: 'test.local', registrationToken: 'bench' });
	process.env.BENCH_HS = HS;
	process.env.BENCH_SERVER_NAME = 'test.local';
	const { account } = await import('../bench/matrix.ts');
	tester = await account('tester');
	roomId = await tester.createRoom({ name: 'Hello' });
}, 600_000);
serve(PORT, () => ({ VITE_HOMESERVER: HS }));

afterAll(() => removeHomeservers([name]));

const hello = (p = page) => p.locator('aside ul li', { hasText: 'Hello' }).waitFor({ timeout: 60_000 });

test('signs in, and a reload restores the session', async () => {
	await page.goto(APP);
	await page.click('button:has-text("Continue")');
	await page.fill('input[autocomplete=username]', 'tester');
	await page.fill('input[autocomplete=current-password]', 'bench-password');
	await page.press('input[autocomplete=current-password]', 'Enter');
	await hello();
	await page.reload();
	await hello();
}, 120_000);

test('a second tab shares the client', async () => {
	const second = await page.context().newPage();
	await second.goto(APP);
	await hello(second);
	await second.close();
});

test("another version's client waits for the store, and has this version's tabs reload", async () => {
	await page.evaluate(() => Object.defineProperty(document, 'hidden', { value: true }));
	const reloaded = page.waitForEvent('load');
	// The same worker at another URL, as a deploy makes it, from a page that isn't the app.
	const other = await page.context().newPage();
	await other.goto(`${APP}favicon.svg`);
	const restored = other.evaluate(
		() =>
			new Promise<void>((resolve) => {
				const w = new SharedWorker('/src/lib/worker/index.ts?v=2', { type: 'module', name: 'matrix' });
				w.port.onmessage = (e) => e.data.t === 'ev' && e.data.topic === 'session' && e.data.data.status === 'ready' && resolve();
				w.port.start();
				// The worker drops a tab once it can take the tab's own lock.
				navigator.locks.request('tab:other', () => new Promise(() => {}));
				w.port.postMessage({ t: 'hello', tabId: 'other' });
				w.port.postMessage({ t: 'sub', topic: 'session' });
			})
	);
	await reloaded;
	await page.close();
	await restored;
	older = other;
}, 120_000);

let older: import('../bench/node_modules/playwright-core').Page;
let newer: import('../bench/node_modules/playwright-core').Page;

test("a newer version doesn't wait on a tab that won't reload", async () => {
	// The last test's client, at ?v=2, is held by a page that never reloads (as a tab frozen in the
	// background, or one in front of someone, does): the newer one still gets the store.
	const told = older.evaluate(
		() =>
			new Promise<string>((resolve) => {
				const w = new SharedWorker('/src/lib/worker/index.ts?v=2', { type: 'module', name: 'matrix' });
				w.port.onmessage = (e) => e.data.t === 'ev' && e.data.topic === 'session' && e.data.data.status === 'error' && resolve(e.data.data.error);
				w.port.start();
				navigator.locks.request('tab:older', () => new Promise(() => {}));
				w.port.postMessage({ t: 'hello', tabId: 'older' });
				w.port.postMessage({ t: 'sub', topic: 'session' });
			})
	);
	newer = await page.context().newPage();
	await newer.goto(`${APP}favicon.svg`);
	await newer.evaluate(
		() =>
			new Promise<void>((resolve) => {
				const w = new SharedWorker('/src/lib/worker/index.ts?v=3', { type: 'module', name: 'matrix' });
				w.port.onmessage = (e) => e.data.t === 'ev' && e.data.topic === 'session' && e.data.data.status === 'ready' && resolve();
				w.port.start();
				navigator.locks.request('tab:newer', () => new Promise(() => {}));
				w.port.postMessage({ t: 'hello', tabId: 'newer' });
				w.port.postMessage({ t: 'sub', topic: 'session' });
			})
	);
	expect(await told).toContain('updated in another tab');
}, 120_000);


test('a worker that stops answering is started over, and the app carries on', async () => {
	// The app, on the current version: it takes the store from the last test's.
	const app = await page.context().newPage();
	await app.goto(APP);
	await hello(app);
	await app.click('aside ul li:has-text("Hello")');
	await tester.send(roomId, { msgtype: 'm.text', body: 'before' });
	await app.getByText('before').first().waitFor({ timeout: 30_000 });

	// Its worker's thread stops dead, as a hung SDK leaves it: it answers nothing, and keeps the
	// store's lock.
	const cdp = await browser.newBrowserCDPSession();
	const { targetInfos } = await cdp.send('Target.getTargets');
	const stuck = targetInfos.find((t) => t.type === 'shared_worker' && t.url.includes('/src/lib/worker/index.ts?worker_file'));
	expect(stuck).toBeDefined();
	const { sessionId } = await cdp.send('Target.attachToTarget', { targetId: stuck!.targetId, flatten: false });
	const toWorker = (id: number, method: string) => cdp.send('Target.sendMessageToTarget', { sessionId, message: JSON.stringify({ id, method }) });
	await toWorker(1, 'Debugger.enable');
	await toWorker(2, 'Debugger.pause');

	// Without a reload, a new worker takes over: what's sent now arrives.
	await tester.send(roomId, { msgtype: 'm.text', body: 'after' });
	await app.getByText('after').first().waitFor({ timeout: 90_000 });

	// The stuck one, should it ever come back, finds the store taken and goes.
	await toWorker(3, 'Debugger.resume');
	const alive = async () => (await cdp.send('Target.getTargets')).targetInfos.some((t) => t.targetId === stuck!.targetId);
	for (const until = Date.now() + 10_000; (await alive()) && Date.now() < until; ) await Bun.sleep(250);
	expect(await alive()).toBe(false);
	await app.close();
}, 180_000);
