// Your settings, end to end: the demo build in Chrome.
//
//   bun test tests/        (from the repo; needs Chrome or Playwright's Chromium, and playwright-core from bench/)
//
// Your avatar sits in the sidebar over the +, and opens your settings in the sidebar in place of
// the chats. Its search then finds settings: by other words for them and through typos, changes a
// switch or a choice right in the results, and opens anything else on its page, pointed out.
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
	await page.evaluate(() => localStorage.clear());
	await page.reload();
	await page.waitForSelector('text=paradoxes', { timeout: 60_000 });
}, 90_000);

afterAll(async () => {
	await browser?.close();
	server?.kill();
});

const sidebar = () => page.locator('aside').first();
const search = () => sidebar().locator('[data-search] input');
const results = () => sidebar().getByRole('option');

const field = 'aside [data-search] input';
const placeholder = (p: Page, text: string) => p.waitForFunction(([sel, t]) => document.querySelector<HTMLInputElement>(sel)?.placeholder === t, [field, text] as const, { timeout: 5000 });
const emptied = () => page.waitForFunction((sel) => document.querySelector<HTMLInputElement>(sel)?.value === '', field, { timeout: 5000 });

const open = async () => {
	if (!(await search().getAttribute('placeholder'))?.includes('settings')) await sidebar().getByRole('button', { name: /^Settings/ }).click();
	await placeholder(page, 'Search settings');
};
const find = async (q: string) => {
	await search().fill(q);
	await results().first().waitFor({ timeout: 5000 });
};
const top = async () => (await results().first().innerText()).split('\n')[0];

test('your avatar is in the sidebar, over the +, and nowhere else', async () => {
	const avatar = page.getByRole('button', { name: /^Settings/ });
	expect(await avatar.count()).toBe(1);
	const a = (await avatar.boundingBox())!;
	const plus = (await sidebar().getByRole('button', { name: 'New' }).boundingBox())!;
	expect(Math.abs(a.x + a.width - (plus.x + plus.width))).toBeLessThan(4);
	expect(a.y + a.height).toBeLessThanOrEqual(plus.y);
}, 30_000);

test('it opens your settings in the sidebar, in place of the chats', async () => {
	await open();
	await sidebar().getByRole('button', { name: 'Appearance' }).waitFor({ timeout: 5000 });
	expect(await sidebar().locator('li button.row').count()).toBe(0);
	// The room stays open beside them.
	expect(await page.locator('section[aria-label]').count()).toBeGreaterThan(0);
	// The search is ready to type in.
	expect(await search().evaluate((el) => el === document.activeElement)).toBe(true);
}, 30_000);

test('the search finds a setting by another word for it', async () => {
	await open();
	await find('dark mode');
	expect(await top()).toBe('Mode');
	await find('block someone');
	expect(await top()).toBe('Ignored people');
	await find('log out');
	expect(await top()).toBe('Sign out');
}, 30_000);

test('and through a typo', async () => {
	await open();
	await find('read reciepts');
	expect(await top()).toBe('Send read receipts');
	await find('notifcation sound');
	expect(await top()).toBe('Notification sound');
}, 30_000);

test('a choice changes right in the results', async () => {
	await open();
	await find('dark mode');
	await results().first().getByRole('button', { name: 'Dark', exact: true }).click();
	expect(await page.evaluate(() => localStorage.getItem('theme'))).toContain('dark');
	await results().first().getByRole('button', { name: 'Light', exact: true }).click();
	expect(await page.evaluate(() => localStorage.getItem('theme'))).toContain('light');
}, 30_000);

test('a switch flips right in the results', async () => {
	await open();
	await find('deleted messages');
	const before = await page.evaluate(() => localStorage.getItem('prefs.showDeleted'));
	await results().first().getByRole('switch').click({ force: true });
	const after = await page.evaluate(() => localStorage.getItem('prefs.showDeleted'));
	expect(after).not.toBe(before);
	expect(after).toBe(before === 'false' ? 'true' : 'false');
}, 30_000);

test('Enter opens the setting on its page, pointed out', async () => {
	await open();
	await find('read receipts');
	await search().press('Enter');
	await emptied();
	const row = sidebar().locator('.setting', { hasText: 'Send read receipts' });
	await row.waitFor({ timeout: 5000 });
	await page.waitForSelector('aside .spotlit', { timeout: 5000 });
	expect(await row.evaluate((el) => el.classList.contains('spotlit'))).toBe(true);
	expect(await row.isVisible()).toBe(true);
}, 30_000);

test('arrows move through the results', async () => {
	await open();
	await find('notifications');
	await search().press('ArrowDown');
	expect(await results().nth(1).getAttribute('aria-selected')).toBe('true');
	await search().press('ArrowUp');
	expect(await results().first().getAttribute('aria-selected')).toBe('true');
}, 30_000);

test('nothing found says so', async () => {
	await open();
	await search().fill('zzqxv');
	await sidebar().getByText('No settings match').waitFor({ timeout: 5000 });
}, 30_000);

test('Escape clears the search, then puts settings away', async () => {
	await open();
	await find('sound');
	await search().press('Escape');
	await emptied();
	await search().press('Escape');
	await placeholder(page, 'Search');
	expect(await sidebar().locator('li button.row').count()).toBeGreaterThan(0);
}, 30_000);

test('⌘, opens them, and again closes them', async () => {
	await page.keyboard.press('ControlOrMeta+Comma');
	await placeholder(page, 'Search settings');
	await page.keyboard.press('ControlOrMeta+Comma');
	await placeholder(page, 'Search');
}, 30_000);

test('on a phone, the avatar is over the + too, and settings fill the list', async () => {
	const phone = await browser.newPage({ viewport: { width: 390, height: 844 }, hasTouch: true, isMobile: true });
	await phone.goto(`http://localhost:${PORT}/`);
	await phone.waitForSelector('text=paradoxes', { timeout: 60_000 });
	await phone.locator('aside').first().getByRole('button', { name: /^Settings/ }).click();
	await placeholder(phone, 'Search settings');
	await phone.locator('aside [data-search] input').fill('accent');
	expect((await phone.locator('aside [role=option]').first().innerText()).split('\n')[0]).toBe('Accent colour');
	await phone.close();
}, 90_000);
