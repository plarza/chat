// The chat list, end to end: the demo build in Chrome.
//
//   bun test tests/        (from the repo; needs Chrome or Playwright's Chromium, and playwright-core from bench/)
//
// With Show chat updates off, a chat whose latest event is one ("aiden accepted an invite") shows
// the message before it; and an invite to a space is in the list to accept, where it was hidden.
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { chromium, type Browser, type Page } from '../bench/node_modules/playwright-core';
import { spawn, type Subprocess } from 'bun';

const PORT = 5398;
let server: Subprocess;
let browser: Browser;
let page: Page;

beforeAll(async () => {
	server = spawn(['bunx', 'vite', 'dev', '--port', String(PORT), '--strictPort', '--bypass-lock'], {
		cwd: new URL('..', import.meta.url).pathname,
		env: { ...process.env, VITE_DEMO: '1' },
		stdout: 'ignore',
		stderr: 'ignore'
	});
	for (let i = 0; i < 60; i++) {
		if (await fetch(`http://localhost:${PORT}/`).then((r) => r.ok, () => false)) break;
		await Bun.sleep(500);
	}
	// Chrome where it's installed, else Playwright's own Chromium.
	browser = await chromium.launch({ channel: 'chrome' }).catch(() => chromium.launch());
	page = await browser.newPage({ viewport: { width: 1280, height: 820 } });
}, 90_000);

afterAll(async () => {
	await browser?.close();
	server?.kill();
});

const load = async (showUpdates: boolean) => {
	await page.goto(`http://localhost:${PORT}/`);
	await page.evaluate((on) => localStorage.setItem('prefs.showUpdates', JSON.stringify(on)), showUpdates);
	await page.reload();
	await page.waitForSelector('text=paradoxes', { timeout: 60_000 });
};
const row = (name: string) => page.locator('aside li button.row', { hasText: name }).first();

test('with chat updates shown, the update is the latest line', async () => {
	await load(true);
	expect(await row('Kai').innerText()).toContain('changed their profile picture');
}, 90_000);

test('with chat updates hidden, the message before it shows instead', async () => {
	await load(false);
	const text = await row('Kai').innerText();
	expect(text).not.toContain('changed their profile picture');
	expect(text).toContain('Single photons?');
}, 30_000);

test('an invite to a space is in the list, to accept', async () => {
	await load(true);
	const invite = row('Reading group');
	expect(await invite.innerText()).toContain('invited you to this space');
	await invite.click();
	await page.getByRole('button', { name: 'Accept' }).waitFor({ timeout: 5000 });
}, 30_000);
