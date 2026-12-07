// Quick reactions, end to end: the demo build in Chrome.
//
//   bun test tests/        (from the repo; needs Chrome or Playwright's Chromium, and playwright-core from bench/)
//
// Four of your reactions, then a + for any other: on a message's hover bar and in its menu, as the
// iPhone app's menu has them.
import { beforeAll, expect, test } from 'bun:test';
import { page, serve } from './support';

const PORT = 5401;
serve(PORT);
beforeAll(async () => {
	await page.goto(`http://localhost:${PORT}/`);
	await page.waitForSelector('text=paradoxes', { timeout: 60_000 });
	await page.getByRole('button', { name: /^general/ }).first().click();
	await page.waitForTimeout(500);
}, 60_000);

const message = () => page.locator('[data-event-id]').last();

test('the hover bar offers four reactions, then the picker', async () => {
	await message().hover();
	const bar = page.getByRole('toolbar').last();
	await bar.waitFor();
	expect(await bar.getByRole('button', { name: /^React / }).count()).toBe(4);
	expect(await bar.getByRole('button', { name: 'Add reaction' }).count()).toBe(1);
}, 30_000);

test('the menu offers the same four, then the picker', async () => {
	await message().click({ button: 'right' });
	const menu = page.getByRole('menu');
	await menu.waitFor();
	expect(await menu.getByRole('button', { name: /^React / }).count()).toBe(4);
	await menu.getByRole('button', { name: 'More reactions' }).click();
	await page.getByPlaceholder(/Search/).last().waitFor();
}, 30_000);

test('a reaction picked from the menu is added', async () => {
	const errors: string[] = [];
	page.on('pageerror', (e) => errors.push(e.message));
	await page.keyboard.press('Escape');
	const before = await message().locator('button[aria-pressed="true"]').count();
	await message().click({ button: 'right' });
	const menu = page.getByRole('menu');
	await menu.waitFor();
	const quick = menu.getByRole('button', { name: /^React / });
	// One not already yours: picking it adds it.
	for (let i = 0; i < (await quick.count()); i++) {
		const key = (await quick.nth(i).getAttribute('aria-label'))!.slice('React '.length);
		if (await message().locator(`button[aria-pressed="true"][aria-label^="${key} "]`).count()) continue;
		await quick.nth(i).click();
		break;
	}
	await page.waitForTimeout(500);
	expect(errors).toEqual([]);
	expect(await message().locator('button[aria-pressed="true"]').count()).toBe(before + 1);
}, 30_000);
