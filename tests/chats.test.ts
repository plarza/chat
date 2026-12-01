// The chat list, end to end: the demo build in Chrome.
//
//   bun test tests/        (from the repo; needs Chrome or Playwright's Chromium, and playwright-core from bench/)
//
// With Show chat updates off, a chat whose latest event is one ("aiden accepted an invite") shows
// the message before it; and an invite to a space is in the list to accept, where it was hidden.
import { expect, test } from 'bun:test';
import { page, serve } from './support';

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
	expect(await invite.innerText()).toContain('invited you to this space');
	await invite.click();
	await page.getByRole('button', { name: 'Accept' }).waitFor({ timeout: 5000 });
}, 30_000);
