// The composer and the keyboard, end to end: the demo build in Chrome.
//
//   bun test tests/        (from the repo; needs Chrome or Playwright's Chromium, and playwright-core from bench/)
//
// Drafts belong to their conversation and shortcuts never reach the message box: moving
// between rooms with Alt+↑/↓ once loaded your last message for editing and kept it as a draft.
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { chromium, type Browser, type Page } from '../bench/node_modules/playwright-core';
import { spawn, type Subprocess } from 'bun';

const PORT = 5399;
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
	await page.goto(`http://localhost:${PORT}/`);
	await page.waitForSelector('text=paradoxes', { timeout: 60_000 });
}, 90_000);

afterAll(async () => {
	await browser?.close();
	server?.kill();
});

const box = () => page.locator('section textarea');
const openRoom = async (name: RegExp) => {
	await page.getByRole('button', { name }).first().click();
	await page.waitForTimeout(500);
};
const current = () => page.locator('aside li button.row[aria-current="page"]').first().innerText();

test('a draft stays with its room through Alt+↑/↓, and no old message comes back', async () => {
	await openRoom(/^general/);
	await box().fill('half a thought');
	const from = await current();

	await box().press('Alt+ArrowDown');
	await page.waitForTimeout(500);
	expect(await current()).not.toBe(from);
	expect(await box().inputValue()).toBe('');
	expect(await page.getByText('Editing').count()).toBe(0);

	await box().press('Alt+ArrowUp');
	await page.waitForTimeout(500);
	expect(await current()).toBe(from);
	expect(await box().inputValue()).toBe('half a thought');
	expect(await page.getByText('Editing').count()).toBe(0);

	// The room passed through is as it was: Alt+↑ in its empty box once started editing there.
	await box().press('Alt+ArrowDown');
	await page.waitForTimeout(500);
	expect(await box().inputValue()).toBe('');
	expect(await page.getByText('Editing').count()).toBe(0);
	await box().press('Alt+ArrowUp');
	await page.waitForTimeout(500);
}, 30_000);

test('editing keeps the draft aside and gives it back', async () => {
	await openRoom(/^paradoxes/);
	await box().fill('');
	await box().press('ArrowUp');
	await page.waitForTimeout(300);
	const editing = await box().inputValue();
	expect(editing.length).toBeGreaterThan(0);
	await box().press('Escape');
	expect(await box().inputValue()).toBe('');

	await box().fill('my draft');
	await page.locator('article[data-item-id]').last().hover();
	await box().press('Shift+Tab');
	await page.keyboard.press('ArrowUp');
	await page.keyboard.press('ArrowDown');
	// Back at the newest message, then a reply: the draft is untouched.
	await page.keyboard.press('r');
	await page.waitForTimeout(300);
	expect(await box().inputValue()).toBe('my draft');
}, 30_000);
