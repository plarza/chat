// Signing in for real, end to end: the app against matrix.aza.network's homeserver (vmhs, run on
// azalab-1 by tests/homeserver.ts), in Chrome.
//
//   bun test tests/session.test.ts      (needs ssh to azalab-1, and Chrome or Playwright's Chromium)
//
// Tabs share one engine, run by one of them, which another takes over when that tab closes; a
// reload restores the session; another version's engine (as after a deploy) waits for the store
// until the tabs on this one have reloaded and gone (two clients on one store corrupt it); and
// search finds anything in a chat's whole history, from the store on OPFS, after a reload too.
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { removeHomeservers, startHomeserver } from './homeserver';
import { browser, page, serve, setPage } from './support';

const name = `chat-test-session-${process.pid}`;

let HS = '';
let tester: Awaited<ReturnType<typeof import('../bench/matrix.ts').account>>;
let roomId = '';
let needleId = '';
beforeAll(async () => {
	HS = await startHomeserver(name, { serverName: 'test.local', registrationToken: 'bench' });
	process.env.BENCH_HS = HS;
	process.env.BENCH_SERVER_NAME = 'test.local';
	const { account } = await import('../bench/matrix.ts');
	tester = await account('tester');
	roomId = await tester.createRoom({ name: 'Hello' });
	// Deep in its history, more than a page back.
	needleId = await tester.send(roomId, { msgtype: 'm.text', body: 'a needle in the haystack' });
	for (let i = 0; i < 700; i++) await tester.send(roomId, { msgtype: 'm.text', body: `hay ${i}` });
}, 600_000);
const APP = serve(() => ({ VITE_HOMESERVER: HS }));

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

test('a session whose store is gone opens on sign-in, holding none of the store\'s files, and signing in works', async () => {
	// A browser of its own, signed out, its engine started.
	const ctx = await browser.newContext({ viewport: { width: 1280, height: 820 } });
	const p = await ctx.newPage();
	await p.goto(APP);
	await p.getByText('Sign in to Chat').waitFor({ timeout: 60_000 });
	// What a device on an older store has: a session, and no store with it.
	await p.evaluate(
		() =>
			new Promise<void>((resolve, reject) => {
				const r = indexedDB.open('chat-meta', 1);
				r.onupgradeneeded = () => r.result.createObjectStore('kv');
				r.onsuccess = () => {
					const tx = r.result.transaction('kv', 'readwrite');
					tx.objectStore('kv').put({ v: 2, storeName: 'chat-gone', key: btoa(String.fromCharCode(...crypto.getRandomValues(new Uint8Array(32)))) }, 'session');
					tx.oncomplete = () => resolve();
					tx.onerror = () => reject(tx.error);
				};
			})
	);
	await p.reload();
	// Signed out, not an error.
	await p.getByText('Sign in to Chat').waitFor({ timeout: 60_000 });
	expect(await p.locator('body').innerText()).not.toContain('Not signed in');
	// And the engine, with no store open, holds none of the store's files: another worker (the
	// next version's engine, say) can have every one of them.
	const held = await p.evaluate(async () => {
		const src = `onmessage = async () => {
			const held = [];
			const dir = await (await navigator.storage.getDirectory()).getDirectoryHandle('.chat', { create: true });
			for await (const [name, h] of dir.entries()) {
				if (h.kind !== 'file') continue;
				try { (await h.createSyncAccessHandle()).close(); } catch { held.push(name); }
			}
			postMessage(held);
		};`;
		const w = new Worker(URL.createObjectURL(new Blob([src], { type: 'text/javascript' })));
		const r = await new Promise<string[]>((resolve) => {
			w.onmessage = (e) => resolve(e.data);
			w.postMessage(0);
		});
		w.terminate();
		return r;
	});
	expect(held).toEqual([]);
	await p.click('button:has-text("Continue")');
	await p.fill('input[autocomplete=username]', 'tester');
	await p.fill('input[autocomplete=current-password]', 'bench-password');
	await p.press('input[autocomplete=current-password]', 'Enter');
	await p.locator('aside ul li', { hasText: 'Hello' }).waitFor({ timeout: 90_000 });
	expect(await p.locator('body').innerText()).not.toContain('OPFS');
	await ctx.close();
}, 240_000);

test('closing the tab that runs the engine, another tab takes it over and carries on', async () => {
	// The first tab runs it; this one joins it.
	const second = await page.context().newPage();
	await second.goto(APP);
	await hello(second);
	await page.close();
	await tester.send(roomId, { msgtype: 'm.text', body: 'after the first tab closed' });
	await second.click('aside ul li:has-text("Hello")');
	await second.getByText('after the first tab closed').first().waitFor({ timeout: 60_000 });
	setPage(second);
}, 120_000);

/** Opens search in the open chat and looks for `term`. */
async function searchFor(p: typeof page, term: string) {
	await p.click('aside ul li:has-text("Hello")');
	if (!(await p.locator('aside[aria-label="Search"]').isVisible())) await p.click('button[aria-label="Search"]');
	await p.fill('aside[aria-label="Search"] input', term);
	await p.press('aside[aria-label="Search"] input', 'Enter');
}

test("search finds a message from a chat's whole history, from the store, after a reload too", async () => {
	await searchFor(page, 'needle');
	// Not read in yet (two pages back): the search waits while the engine reads it, no asking again.
	await page.locator('aside[aria-label="Search"] mark', { hasText: 'needle' }).first().waitFor({ timeout: 90_000 });
	await page.reload();
	await hello();
	await searchFor(page, 'haystack');
	await page.locator('aside[aria-label="Search"] mark', { hasText: 'haystack' }).first().waitFor({ timeout: 10_000 });
}, 180_000);

test('search results scroll back to the first message, loading as they go', async () => {
	await searchFor(page, 'hay');
	const pane = page.locator('aside[aria-label="Search"]');
	// Its answer, not the last search's: the newest message first.
	await pane.locator('button', { hasText: 'hay 699' }).waitFor({ timeout: 10_000 });
	// Every "hay" message and the haystack, newest first, by scrolling alone.
	const first = pane.locator('button', { hasText: 'a needle in the haystack' });
	for (const until = Date.now() + 60_000; !(await first.count()) && Date.now() < until; await Bun.sleep(100)) {
		await pane.locator('.scroll').evaluate((el) => el.scrollTo(0, el.scrollHeight));
	}
	await first.waitFor({ timeout: 1000 });
	await pane.locator('.animate-spin').waitFor({ state: 'detached', timeout: 10_000 });
	expect(await pane.locator('button', { hasText: /^.*hay \d+/ }).count()).toBe(700);
	expect(await pane.getByRole('button', { name: 'More', exact: true }).count()).toBe(0);
	await first.click();
	// A hit is only useful if the actual message scrolls into view.
	await page.waitForFunction((id) => {
		const row = document.querySelector(`article[data-event-id="${CSS.escape(id)}"]`);
		if (!row) return false;
		const rect = row.getBoundingClientRect();
		return row.contains(document.elementFromPoint(rect.x + rect.width / 2, rect.y + rect.height / 2));
	}, needleId, { timeout: 15_000 });
}, 120_000);

test('a rejected context request leaves the previous search result open', async () => {
	await page.evaluate(async (id) => {
		const { ui } = await import('/src/lib/client/state.svelte.ts' as string);
		ui.jump(ui.roomId, id);
	}, '$missing');
	await page.getByText('Couldn’t load that message').waitFor({ timeout: 15_000 });
	expect(await page.locator('article[data-event-id]', { hasText: 'a needle in the haystack' }).isVisible()).toBe(true);
}, 30_000);

/**
 * Starts an engine of another version (at its own URL, as a deploy makes it) from a page that
 * isn't the app, and answers once its session is `until`: its error, if it has one.
 */
function otherVersion(p: typeof page, v: number, until: 'ready' | 'error') {
	return p.evaluate(
		([v, until]) =>
			new Promise<string>((resolve) => {
				const w = new Worker(`/src/lib/worker/index.ts?v=${v}`, { type: 'module', name: 'chat-engine' });
				const { port1, port2 } = new MessageChannel();
				w.postMessage({ t: 'connect' }, [port2]);
				const seen = ((globalThis as unknown as { seen?: Record<string, string> }).seen ??= {});
				port1.onmessage = (e) => {
					if (e.data.t !== 'ev' || e.data.topic !== 'session') return;
					seen[`${v}:${e.data.data.status}`] = String(e.data.data.error ?? '');
					if (e.data.data.status === until) resolve(String(e.data.data.error ?? ''));
				};
				port1.start();
				// The engine drops a tab once it can take the tab's own lock.
				navigator.locks.request(`tab:v${v}`, () => new Promise(() => {}));
				port1.postMessage({ t: 'hello', tabId: `v${v}` });
				port1.postMessage({ t: 'sub', topic: 'session' });
			}),
		[v, until] as const
	);
}

/** What an engine started by `otherVersion` last said, once its session is `status`. */
async function said(p: typeof page, v: number, status: string, ms = 60_000) {
	for (const until = Date.now() + ms; Date.now() < until; await Bun.sleep(250)) {
		const s = await p.evaluate((k) => (globalThis as unknown as { seen?: Record<string, string> }).seen?.[k], `${v}:${status}`);
		if (s !== undefined) return s;
	}
	throw new Error(`version ${v} never said ${status}`);
}

let older: typeof page;

test("another version's engine waits for the store, and has this version's tabs reload", async () => {
	await page.evaluate(() => Object.defineProperty(document, 'hidden', { value: true }));
	const reloaded = page.waitForEvent('load');
	older = await page.context().newPage();
	await older.goto(`${APP}favicon.svg`);
	const restored = otherVersion(older, 2, 'ready');
	await reloaded;
	await page.close();
	await restored;
}, 120_000);

test("a newer version doesn't wait on a tab that won't reload", async () => {
	// The last test's engine, at ?v=2, is run by a page that never reloads (as a tab frozen in the
	// background, or one in front of someone, does): the newer one still gets the store.
	const newer = await page.context().newPage();
	await newer.goto(`${APP}favicon.svg`);
	await otherVersion(newer, 3, 'ready');
	expect(await said(older, 2, 'error')).toContain('updated in another tab');
	await older.close();
	await newer.close();
}, 120_000);

test('an engine that stops answering is started over, and the app carries on', async () => {
	// The app, on the current version: it takes the store from the last test's.
	const app = await page.context().newPage();
	await app.goto(APP);
	await hello(app);
	await app.click('aside ul li:has-text("Hello")');
	await tester.send(roomId, { msgtype: 'm.text', body: 'before' });
	await app.getByText('before').first().waitFor({ timeout: 30_000 });

	// Its engine's thread stops dead, as a hung SDK leaves it: it answers nothing, and keeps the
	// store's lock.
	const cdp = await browser.newBrowserCDPSession();
	const { targetInfos } = await cdp.send('Target.getTargets');
	const stuck = targetInfos.find((t) => t.type === 'worker' && t.url.includes('/src/lib/worker/index.ts?worker_file'));
	expect(stuck).toBeDefined();
	const { sessionId } = await cdp.send('Target.attachToTarget', { targetId: stuck!.targetId, flatten: false });
	const toWorker = (id: number, method: string) => cdp.send('Target.sendMessageToTarget', { sessionId, message: JSON.stringify({ id, method }) });
	// Paused once its JavaScript next runs (a message arriving wakes it), and only then stuck.
	const paused = new Promise<void>((resolve) => cdp.on('Target.receivedMessageFromTarget', (e) => e.sessionId === sessionId && JSON.parse(e.message).method === 'Debugger.paused' && resolve()));
	await toWorker(1, 'Debugger.enable');
	await toWorker(2, 'Debugger.pause');
	await tester.send(roomId, { msgtype: 'm.text', body: 'wakes it' });
	await paused;

	// Without a reload, a new engine takes over: what's sent now arrives.
	await tester.send(roomId, { msgtype: 'm.text', body: 'after' });
	await app.getByText('after').first().waitFor({ timeout: 90_000 });
	// And the stuck one, let go by the debugger, never holds the store again: one engine has it,
	// and the app carries on.
	await toWorker(3, 'Debugger.resume').catch(() => undefined);
	await cdp.send('Target.detachFromTarget', { sessionId }).catch(() => undefined);
	await tester.send(roomId, { msgtype: 'm.text', body: 'after it came back' });
	await app.getByText('after it came back').first().waitFor({ timeout: 30_000 });
	const holders = await app.evaluate(async () => (await navigator.locks.query()).held?.filter((l) => l.name === 'matrix-store').length ?? 0);
	expect(holders).toBe(1);
	await app.close();
}, 180_000);
