// The update on the web: what the app before this one left in the browser (its store on OPFS, its
// encryption keys in IndexedDB) opens in this one, at the same address.
//
//   tests/remote.sh web-update
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { existsSync, symlinkSync } from 'node:fs';
import { chromium, type Browser, type BrowserContext, type Page } from '../bench/node_modules/playwright-core';
import { freePort, removeHomeservers, startHomeserver } from './homeserver';
import { dev } from './support';

const name = `chat-test-web-update-${process.pid}`;
const root = new URL('..', import.meta.url).pathname;
const port = freePort();
const APP = `http://localhost:${port}/`;
const LONG = 300;
let HS = '';
let browser: Browser;
let context: BrowserContext;
let page: Page;
let server: Awaited<ReturnType<typeof dev>>;
let ben: Awaited<ReturnType<typeof import('../bench/matrix.ts').account>>;
let long = '';

const row = (text: string) => page.locator('aside ul li', { hasText: text });
async function serve(dir: string) {
	server?.kill();
	await server?.exited;
	server = await dev(dir, port, { VITE_HOMESERVER: HS });
}
/** Folders the app keeps its stores in. */
const folders = () => page.evaluate(async () => {
	const names: string[] = [];
	for await (const name of (await navigator.storage.getDirectory()).keys()) names.push(name);
	return names;
});

beforeAll(async () => {
	HS = await startHomeserver(name, { serverName: 'test.local', registrationToken: 'bench' });
	process.env.BENCH_HS = HS;
	process.env.BENCH_SERVER_NAME = 'test.local';
	const { account } = await import('../bench/matrix.ts');
	await account('ana');
	ben = await account('ben');
	long = await ben.createRoom({ name: 'Long', invite: ['@ana:test.local'] });
	for (let i = 0; i < LONG; i++) await ben.send(long, { msgtype: 'm.text', body: `long ${i}` });
	const modules = `${root}sdk/.old/web/node_modules`;
	if (!existsSync(modules)) symlinkSync('../../../node_modules', modules);
	await serve(`${root}sdk/.old/web`);
	browser = await chromium.launch(process.env.CHAT_CHROME ? { executablePath: process.env.CHAT_CHROME } : { channel: 'chrome' });
	context = await browser.newContext({ viewport: { width: 1280, height: 820 } });
	context.on('weberror', (e) => console.error(`[page] ${e.error().stack ?? e.error().message}`));
	page = await context.newPage();
}, 600_000);

afterAll(async () => {
	await browser?.close();
	server?.kill();
	await removeHomeservers([name]);
});

test('an account of the app before this one is still signed in, with its keys and every message', async () => {
	await page.goto(APP);
	await page.click('button:has-text("Continue")');
	await page.fill('input[autocomplete=username]', 'ana');
	await page.fill('input[autocomplete=current-password]', 'bench-password');
	await page.press('input[autocomplete=current-password]', 'Enter');
	// Invited, she joins, and makes an encrypted chat of her own: only this device has its key.
	const device = await page.evaluate(async (long) => {
		const { sdk, subscribe } = await import('/src/lib/client/bridge.ts' as string);
		const ready = await new Promise<{ deviceId: string }>((r) => subscribe('session', (s: any) => s.status === 'ready' && s.deviceId && r(s)));
		await sdk.joinRoom({ idOrAlias: long });
		const secret = await sdk.createRoom({ name: 'Secret', encrypted: true });
		(globalThis as any).secret = secret;
		return ready.deviceId;
	}, long);
	await row('Secret').click();
	const field = page.locator('section textarea');
	for (let i = 0; i < 5; i++) {
		await field.fill(`only here ${i}`);
		await field.press('Enter');
		await page.locator('article', { hasText: `only here ${i}` }).first().waitFor();
	}
	await row('Long').click();
	await page.getByText(`long ${LONG - 1}`).first().waitFor({ timeout: 60_000 });
	// Its history comes in behind.
	await Bun.sleep(8_000);
	expect(await folders()).toContain('.chat');
	await page.goto('about:blank');

	await serve(root);
	await page.goto(APP);
	await row('Secret').waitFor({ timeout: 60_000 });
	expect(await page.getByText('Sign in to Chat').count()).toBe(0);
	const now = await page.evaluate(async () => {
		const { subscribe } = await import('/src/lib/client/bridge.ts' as string);
		return new Promise<string>((r) => subscribe('session', (s: any) => s.status === 'ready' && s.deviceId && r(s.deviceId)));
	});
	expect(now).toBe(device);
	await row('Secret').click();
	for (let i = 0; i < 5; i++) await page.locator('article', { hasText: `only here ${i}` }).first().waitFor({ timeout: 30_000 });
	// Found by part of a word, in what the old store held.
	const found = await page.evaluate(async (long) => {
		const { sdk } = await import('/src/lib/client/bridge.ts' as string);
		for (let tries = 0; tries < 64; tries++) {
			const p = await sdk.searchPage({ term: 'ong', roomIds: [long], limit: 400, advance: true });
			if (!p.pending) return p.hits.map((h: { text: string }) => h.text);
		}
		return [];
	}, long);
	expect(found).toEqual(Array.from({ length: LONG }, (_, i) => `long ${LONG - 1 - i}`));
	// The old store went once everything was over.
	for (let i = 0; i < 64 && (await folders()).includes('.chat'); i++) await Bun.sleep(500);
	expect(await folders()).not.toContain('.chat');
	// And it opens again on its own.
	await page.reload();
	await row('Secret').click();
	await page.locator('article', { hasText: 'only here 4' }).first().waitFor({ timeout: 30_000 });
	await field.fill('from the new one');
	await field.press('Enter');
	await page.locator('article', { hasText: 'from the new one' }).first().waitFor();
}, 300_000);
