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

const hello = (p = page) => p.locator('aside [data-room-key]', { hasText: 'Hello' }).waitFor({ timeout: 60_000 });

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

test('account data from another device updates quick reactions in both open tabs', async () => {
	const second = await page.context().newPage();
	const key = 'network.aza.chat.reactions';
	const list = ['🧩', '👍', '❤️', '😮'];
	try {
		await second.goto(APP);
		await hello(second);
		await tester.accountData(key, { reactions: list });
		await tester.send(roomId, { msgtype: 'm.text', body: 'Check reactions' });
		for (const tab of [page, second]) {
			await tab.waitForFunction(async ({ key, first }) => {
				const { sdk } = await import('/src/lib/client/bridge.ts' as string);
				const { reactions } = await import('/src/lib/client/reactions.svelte.ts' as string);
				return (await sdk.getAccountData(key))?.reactions?.[0] === first && reactions.first === first;
			}, { key, first: list[0] }, { timeout: 8192, polling: 128 });
			const actual = await tab.evaluate(async () => {
				const { reactions } = await import('/src/lib/client/reactions.svelte.ts' as string);
				return [...reactions.list];
			});
			expect(actual).toEqual(list);
		}
	} finally {
		await tester.accountData(key, { reactions: ['❤️', '👍', '😂', '😮'] });
		await second.close();
	}
}, 32_768);

test('reloading a tab restores its unsent draft without sharing it with a different tab', async () => {
	const second = await page.context().newPage();
	const draft = 'Still writing 🌱';
	const open = async () => {
		await hello(second);
		await second.click('aside [data-room-key]:has-text("Hello")');
		await second.locator('section textarea').waitFor();
	};
	try {
		await second.goto(APP);
		await open();
		const field = second.locator('section textarea');
		await field.fill(draft);
		await second.waitForFunction(() => Object.keys(sessionStorage).some((key) => key.startsWith('chat.draft.')), null, { timeout: 8192 });
		expect(await second.evaluate(() => JSON.stringify(sessionStorage))).not.toContain(draft);
		expect(await page.evaluate(() => Object.keys(sessionStorage).some((key) => key.startsWith('chat.draft.')))).toBe(false);
		await second.reload();
		await open();
		await second.waitForFunction((text) => document.querySelector<HTMLTextAreaElement>('section textarea')?.value === text, draft, { timeout: 8192 });
		await field.fill('');
		await second.reload();
		await open();
		expect(await field.inputValue()).toBe('');
		expect(await second.evaluate(() => Object.keys(sessionStorage).some((key) => key.startsWith('chat.draft.')))).toBe(false);
	} finally { await second.close(); }
}, 65_536);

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
			const look = async (dir) => {
				for await (const [name, h] of dir.entries()) {
					if (h.kind === 'directory') await look(h);
					else try { (await h.createSyncAccessHandle()).close(); } catch { held.push(name); }
				}
			};
			await look(await navigator.storage.getDirectory());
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
	await p.locator('aside [data-room-key]', { hasText: 'Hello' }).waitFor({ timeout: 90_000 });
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
	await second.click('aside [data-room-key]:has-text("Hello")');
	await second.getByText('after the first tab closed').first().waitFor({ timeout: 60_000 });
	setPage(second);
}, 120_000);

test('a resize cannot pull a newer thumb drag back to the previous row', async () => {
	const timeline = page.locator('section [data-timeline][data-live]');
	await timeline.waitFor({ timeout: 30_000 });
	// Use actual messages and moving spacers. Wait for the loaded history
	// count because the DOM holds only the rows around the current position.
	await page.waitForFunction(() => {
		const area = document.querySelector<HTMLElement>('section [data-timeline]')!;
		if (Number(area.dataset.messages) >= 500) return true;
		// It opens at its end, which is where its scroll counts from.
		area.querySelector('.aza-scroller')!.scrollTop = -1e9;
		return false;
	}, undefined, { polling: 100, timeout: 60_000 });
	const groups = await timeline.locator('.aza-scroller').evaluate(async (node) => {
		const el = node as HTMLElement;
		const observed = [];
		for (let round = 0; round < 3; round++) {
			const messages = new Set<string>();
			for (const fraction of [0.8, 0.2, 0.5, 1]) {
				el.style.width = round % 2 ? '96%' : '98%';
				await new Promise(requestAnimationFrame);
				el.scrollTop = -fraction * (el.scrollHeight - el.clientHeight);
				for (let n = 0; n < 5; n++) await new Promise(requestAnimationFrame);
				const rect = el.getBoundingClientRect();
				const centre = (rect.top + rect.bottom) / 2;
				const hit = Array.from(el.querySelectorAll<HTMLElement>('[data-item-id]')).find((row) => {
					const r = row.getBoundingClientRect();
					return r.height > 0 && r.bottom > centre - 32 && r.top < centre + 32;
				});
				if (hit) messages.add(hit.dataset.itemId!);
			}
			observed.push(messages.size);
		}
		el.style.removeProperty('width');
		return observed;
	});
	expect(groups).toEqual([4, 4, 4]);
}, 120_000);

/** Opens search in the open chat and looks for `term`. */
async function searchFor(p: typeof page, term: string) {
	await p.click('aside [data-room-key]:has-text("Hello")');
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
	// The initial context fits on a tall screen. It must stay on the hit
	// as the next page arrives, even though it started at the bottom.
	await page.setViewportSize({ width: 1280, height: 1200 });
	await first.click();
	await page.waitForFunction(() => Number(document.querySelector<HTMLElement>('section [data-timeline]')?.dataset.messages) >= 50,
		undefined, { timeout: 15_000 });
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
	await page.getByText('That message isn’t in this chat any more').waitFor({ timeout: 15_000 });
	const row = page.locator('article[data-event-id]', { hasText: 'a needle in the haystack' });
	expect(await row.isVisible()).toBe(true);
	expect(await row.evaluate((el) => {
		const r = el.getBoundingClientRect();
		return el.contains(document.elementFromPoint(r.x + r.width / 2, r.y + r.height / 2));
	})).toBe(true);
	await page.setViewportSize({ width: 1280, height: 820 });
}, 30_000);

/**
 * Starts an engine of another version (at its own URL, as a deploy makes it) from a page that
 * isn't the app, and answers once its session is `until`: its error, if it has one.
 */
function otherVersion(p: typeof page, v: number, until: 'ready' | 'error') {
	return p.evaluate(
		async ([v, until]) => {
			// As a tab of that version does (@aza/store's Link): its worker has a name of its own.
			const { alive } = await import('/.deps/protocol/store/web/src/protocol.ts' as string);
			const w = new Worker(`/src/lib/worker/index.ts?v=${v}`, { type: 'module', name: 'chat-engine' }), from = `v${v}`;
			const seen = ((globalThis as unknown as { seen?: Record<string, string> }).seen ??= {});
			// The engine drops a tab once it can take the tab's own lock.
			void navigator.locks.request(alive(`chat:/src/lib/worker/index.ts?v=${v}`, from), () => new Promise(() => {}));
			w.postMessage({ t: 'setup' });
			return new Promise<string>((resolve) => {
				let era = '';
				w.onmessage = ({ data: m }) => {
					if (m.t === 'up') { era = m.era; w.postMessage({ t: 'live', id: 1, spec: 'session', from, era }); }
					if (m.t !== 'update') return;
					const state = JSON.parse(new TextDecoder().decode(m.bytes));
					seen[`${v}:${state.status}`] = String(state.error ?? '');
					if (state.status === until) resolve(String(state.error ?? ''));
					w.postMessage({ t: 'next', id: 1, from, era });
				};
			});
		},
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
	await app.click('aside [data-room-key]:has-text("Hello")');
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

test('sign-out removes local access in every tab while the server is still revoking', async () => {
	const context = page.context();
	const a = await context.newPage();
	const b = await context.newPage();
	await a.goto(APP);
	await hello(a);
	await b.goto(APP);
	await hello(b);
	await b.evaluate(async () => {
		const { lightbox } = await import('/src/lib/components/Lightbox.svelte' as string);
		const { confirm, toast } = await import('/.deps/ui/ui-web/src/index.ts' as string);
		lightbox.open = { source: '{"local":"left"}', filename: 'Previous account.png' };
		toast('Previous account', { undo: () => {} });
		Object.assign(window, { decision: confirm({ title: 'Remove previous file?', action: 'Remove' }) });
	});
	await b.getByText('Remove previous file?').waitFor();
	const gate = Promise.withResolvers<void>();
	const started = Promise.withResolvers<void>();
	const path = '**/_matrix/client/v3/logout*';
	await context.route(path, async (route) => {
		started.resolve();
		await gate.promise;
		await route.continue();
	});
	try {
		await a.evaluate(async () => {
			const { sdk } = await import('/src/lib/client/bridge.ts' as string);
			Object.assign(window, { logoutDone: sdk.logout() });
		});
		await Promise.race([started.promise, Bun.sleep(10_000).then(() => { throw new Error('No logout request'); })]);
		for (const tab of [a, b]) {
			await tab.getByText('Sign in to Chat').waitFor({ timeout: 5000 });
			expect(await tab.locator('aside [data-room-key]').count()).toBe(0);
		}
		expect(await b.evaluate(async () => {
			const { lightbox } = await import('/src/lib/components/Lightbox.svelte' as string);
			return !!lightbox.open;
		})).toBe(false);
		// What was being asked and said of the account before is gone with it.
		await b.locator('dialog, .aza-toast').first().waitFor({ state: 'detached', timeout: 5000 });
		expect(await b.locator('dialog, .aza-toast').count()).toBe(0);
		expect(await b.evaluate(() => (window as unknown as { decision: Promise<boolean> }).decision)).toBe(false);
		const stored = await a.evaluate(async () => {
			const { kv } = await import('/src/lib/worker/kv.ts' as string);
			return !!await kv.get('session');
		});
		expect(stored).toBe(false);
	} finally {
		gate.resolve();
		await a.evaluate(() => (window as unknown as { logoutDone: Promise<void> }).logoutDone);
		await context.unroute(path);
		await b.close();
		await a.close();
	}
}, 60_000);
