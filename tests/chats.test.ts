// The chat list, end to end: the demo build in Chrome.
//
//   bun test tests/        (from the repo; needs Chrome or Playwright's Chromium, and playwright-core from bench/)
//
// With Show chat updates off, a chat whose latest event is one ("aiden accepted an invite") shows
// the message before it; and an invite to a space is in the list to accept, where it was hidden.
import { expect, test } from 'bun:test';
import { browser, page, serve } from './support';

const PORT = 5398;
serve(PORT);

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
	// What it is first, then who asked: the end of a long line is what's cut.
	expect(await invite.innerText()).toContain('Space · Val');
	await invite.click();
	await page.getByRole('button', { name: 'Accept' }).waitFor({ timeout: 5000 });
}, 30_000);

test('Return in the search opens the best match, and clears the search', async () => {
	await load(true);
	const search = page.locator('aside [data-search] input');
	await search.fill('para');
	await search.press('Enter');
	await page.locator('aside li button.row[aria-current="page"]', { hasText: 'paradoxes' }).waitFor({ timeout: 5000 });
	expect(await search.inputValue()).toBe('');
}, 30_000);

test('searching a room finds messages as you type', async () => {
	await load(true);
	await row('paradoxes').click();
	await page.getByRole('button', { name: 'Search', exact: true }).click();
	await page.getByPlaceholder('Search messages').fill('box');
	await page.locator('aside[aria-label="Search"] mark').first().waitFor({ timeout: 5000 });
}, 30_000);

test('on a phone, going back from a chat with its settings open leaves the list as it was', async () => {
	const phone = await browser.newPage({ viewport: { width: 390, height: 844 }, hasTouch: true, isMobile: true });
	await phone.goto(`http://localhost:${PORT}/`);
	await phone.waitForSelector('text=paradoxes', { timeout: 60_000 });
	await phone.locator('aside li button.row', { hasText: 'paradoxes' }).first().click();
	await phone.locator('header').getByRole('button', { name: 'More' }).click();
	await phone.getByRole('menuitem', { name: 'Settings' }).click();
	await phone.getByRole('heading', { name: 'Chat settings' }).waitFor({ timeout: 5000 });
	await phone.locator('[aria-label="Settings"]').getByRole('button', { name: 'Back' }).click();
	await phone.waitForTimeout(600);
	await phone.locator('section[aria-label="paradoxes"] header').getByRole('button', { name: 'Back', exact: true }).click();
	await phone.waitForTimeout(800);
	expect(await phone.getByRole('heading', { name: 'Chat settings' }).count()).toBe(0);
	expect(await phone.locator('aside li button.row', { hasText: 'quantum' }).first().isVisible()).toBe(true);
	await phone.close();
}, 60_000);
