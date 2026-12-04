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
import { page, serve } from './support';

const PORT = 5397;
const APP = `http://localhost:${PORT}/`;
const name = `chat-test-session-${process.pid}`;

let HS = '';
beforeAll(async () => {
	HS = await startHomeserver(name, { serverName: 'test.local', registrationToken: 'bench' });
	process.env.BENCH_HS = HS;
	process.env.BENCH_SERVER_NAME = 'test.local';
	const { account } = await import('../bench/matrix.ts');
	await (await account('tester')).createRoom({ name: 'Hello' });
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
	const newer = await page.context().newPage();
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
