// Emoji search, end to end: the demo build in Chrome.
//
//   bun test tests/        (from the repo; needs Chrome or Playwright's Chromium, and playwright-core from bench/)
//
// As aza/spotlight's (client/emoji-search.ts, and the iPhone's EmojiSearch.swift): by name and
// keyword, typos and all, by meaning, and the common one first.
import { beforeAll, expect, test } from 'bun:test';
import { page, serve } from './support';

const APP = serve();
beforeAll(async () => {
	await page.goto(APP);
	await page.waitForSelector('text=paradoxes', { timeout: 60_000 });
	await page.getByRole('button', { name: /^general/ }).first().click();
	await page.waitForTimeout(500);
}, 60_000);

test('emoji search forgives typos, finds by meaning, and puts the common one first', async () => {
	await page.locator('section').getByRole('button', { name: 'Emoji' }).last().click();
	const search = page.getByPlaceholder('Search emoji');
	await search.waitFor();
	const results = () => page.getByRole('dialog').last().locator('button.cell').allInnerTexts();
	const first = async (q: string, n: number) => {
		await search.fill(q);
		await page.waitForTimeout(300);
		return (await results()).slice(0, n);
	};
	// Misspelt, and not a keyword of either: found by what it means.
	expect(await first('quriky', 2)).toEqual(['😜', '🤪']);
	// A keyword that is the word, ahead of a name that only starts with it (🍭 lollipop).
	expect((await first('lol', 1))[0]).toBe('😂');
	// Of matches about as good, the common one: not 🏩 love hotel.
	expect((await first('love', 1))[0]).toBe('❤️');
	expect((await first('party', 1))[0]).toBe('🎉');
}, 30_000);

test('the first screen is usable before search data arrives, with bounded work on a distant jump', async () => {
	await page.keyboard.press('Escape');
	await page.reload();
	await page.waitForSelector('text=paradoxes', { timeout: 60_000 });
	await page.getByRole('button', { name: /^general/ }).first().click();
	let unblock!: () => void;
	const gate = new Promise<void>((done) => { unblock = done; });
	await page.route('**/emoji-meaning.json', async (route) => { await gate; await route.continue(); });
	const grid = page.getByRole('dialog', { name: 'Emoji' });
	try {
		await page.locator('section').getByRole('button', { name: 'Emoji' }).last().click();
		await grid.getByRole('button', { name: 'grinning face', exact: true }).waitFor({ timeout: 3000 });
		await grid.getByRole('button', { name: 'Flags', exact: true }).click();
	} finally { unblock(); }
	await grid.locator('.cells .cell').filter({ hasText: '🏁' }).first().waitFor();
	await page.waitForTimeout(150);
	expect(await grid.locator('button.cell').count()).toBeLessThan(240);
	await grid.getByRole('button', { name: 'Smileys & emotion', exact: true }).click();
	await grid.getByRole('button', { name: 'grinning face', exact: true }).click();
	await page.unroute('**/emoji-meaning.json');
}, 45_000);
