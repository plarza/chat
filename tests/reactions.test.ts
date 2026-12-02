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
