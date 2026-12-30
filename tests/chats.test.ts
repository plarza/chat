// The chat list, end to end: the demo build in Chrome.
//
//   bun test tests/        (from the repo; needs Chrome or Playwright's Chromium, and playwright-core from bench/)
//
// With Show chat updates off, a chat whose latest event is one ("aiden accepted an invite") shows
// the message before it; and an invite to a space is in the list to accept, where it was hidden.
import { expect, test } from 'bun:test';
import { browser, page, serve } from './support';
import { pieces } from '../src/lib/client/snippet';

test('search marks accented words without interpreting ordinary text as a custom emoji', () => {
	const parts = pieces('￼ Crème brûlée :box:', 'creme box', { ':box:': 'mxc://test/box' });
	expect(parts.map((p) => p.text).join('')).toBe('￼ Crème brûlée :box:');
	expect(parts.filter((p) => p.hit).map((p) => p.text)).toEqual(['Crème']);
	expect(parts.at(-1)?.mxc).toBe('mxc://test/box');
});

const APP = serve();

const load = async (showUpdates: boolean) => {
	await page.goto(APP);
	await page.evaluate((on) => localStorage.setItem('prefs.showUpdates', JSON.stringify(on)), showUpdates);
	await page.reload();
	await page.waitForSelector('text=paradoxes', { timeout: 60_000 });
};
/** By its name: a preview can begin with one too. */
const row = (name: string) => page.locator('aside [data-room-key] button.row').filter({ has: page.getByText(new RegExp(`^${name}$`, 'i')) }).first();

test('a malformed room link still opens Chat and the next room has a working link', async () => {
	await page.goto(APP + '#!%xy');
	await row('paradoxes').click();
	await page.waitForFunction(() => location.hash.startsWith('#!') && !location.hash.includes('%xy'));
	await page.reload();
	await page.locator('article[data-event-id]').first().waitFor();
}, 90_000);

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
	await page.locator('aside [data-room-key] button.row[aria-current="page"]', { hasText: 'paradoxes' }).waitFor({ timeout: 5000 });
	expect(await search.inputValue()).toBe('');
}, 30_000);

test('searching as you type and clearing the search updates the results', async () => {
	await load(true);
	await row('paradoxes').click();
	await page.getByRole('button', { name: 'Search', exact: true }).click();
	const input = page.getByPlaceholder('Search messages');
	const match = page.locator('aside[aria-label="Search"] mark').first();
	await input.fill('box');
	await match.waitFor({ timeout: 5000 });
	await input.fill('');
	await match.waitFor({ state: 'detached', timeout: 2000 });
}, 30_000);

test('reopening a room normally does not repeat the last search jump', async () => {
	await load(true);
	await row('paradoxes').click();
	await page.getByRole('button', { name: 'Search', exact: true }).click();
	const pane = page.locator('aside[aria-label="Search"]');
	await pane.getByPlaceholder('Search messages').fill('box');
	await pane.locator('mark').first().click();
	await page.locator('.flash article').first().waitFor({ timeout: 3000 });
	await row('quantum').click();
	await page.locator('section[aria-label="quantum"]').waitFor({ timeout: 3000 });
	await row('paradoxes').click();
	await page.locator('article[data-event-id]', { hasText: 'Fine. One box.' }).waitFor({ timeout: 3000 });
	expect(await page.getByText('Jump to present').count()).toBe(0);
	expect(await page.getByText('That message isn’t in this chat any more').count()).toBe(0);
}, 90_000);

test('an unavailable message leaves the open chat in place', async () => {
	await load(true);
	await row('paradoxes').click();
	const message = page.locator('article[data-event-id]', { hasText: 'Fine. One box.' });
	await message.waitFor();
	await page.evaluate(async () => {
		const { ui } = await import('/src/lib/client/state.svelte.ts' as string);
		ui.jump(ui.roomId, '$missing');
	});
	await page.getByText('That message isn’t in this chat any more').waitFor({ timeout: 3000 });
	expect(await message.isVisible()).toBe(true);
}, 90_000);

test('a phone or tablet reveals the selected message under the search pane', async () => {
	for (const width of [390, 834]) {
		const p = await browser.newPage({ viewport: { width, height: 844 }, hasTouch: true, isMobile: true });
		try {
			await p.goto(APP);
			await p.locator('aside [data-room-key] button.row', { hasText: 'paradoxes' }).first().tap();
			await p.getByRole('button', { name: 'Search', exact: true }).tap();
			const pane = p.locator('aside[aria-label="Search"]');
			await pane.getByPlaceholder('Search messages').fill('box');
			await pane.locator('mark').first().tap();
			await pane.waitFor({ state: 'hidden', timeout: 3000 });
			await p.locator('article[data-event-id]', { hasText: 'Fine. One box.' }).tap({ trial: true, timeout: 3000 });
		} finally {
			await p.close();
		}
	}
}, 90_000);

test('on a phone, going back from a chat with its settings open leaves the list as it was', async () => {
	const phone = await browser.newPage({ viewport: { width: 390, height: 844 }, hasTouch: true, isMobile: true });
	await phone.goto(APP);
	await phone.waitForSelector('text=paradoxes', { timeout: 60_000 });
	await phone.locator('aside [data-room-key] button.row', { hasText: 'paradoxes' }).first().click();
	await phone.locator('header').getByRole('button', { name: 'More' }).click();
	await phone.getByRole('menuitem', { name: 'Settings' }).click();
	await phone.getByRole('heading', { name: 'Chat settings' }).waitFor({ timeout: 5000 });
	await phone.locator('[aria-label="Settings"]').getByRole('button', { name: 'Back' }).click();
	await phone.waitForTimeout(600);
	await phone.locator('section[aria-label="paradoxes"] header').getByRole('button', { name: 'Back', exact: true }).click();
	await phone.waitForTimeout(800);
	expect(await phone.getByRole('heading', { name: 'Chat settings' }).count()).toBe(0);
	expect(await phone.locator('aside [data-room-key] button.row', { hasText: 'quantum' }).first().isVisible()).toBe(true);
	await phone.close();
}, 60_000);

test('three views of one chat see the same list after sending and reopening', async () => {
	await load(true);
	await row('paradoxes').click();
	await page.locator('article[data-event-id]').first().waitFor();
	const result = await page.evaluate(async () => {
		const path = '/src/lib/client/state.svelte.ts';
		const { ui, TimelineView } = await import(path);
		const { sdk } = await import('/src/lib/client/bridge.ts' as string);
		const a = new TimelineView(ui.roomId);
		const b = new TimelineView(ui.roomId);
		try {
			await sdk.send({ roomId: ui.roomId, body: 'same chat' });
			const c = new TimelineView(ui.roomId);
			await Promise.resolve();
			const rows = [a, b, c].map((v) => v.items);
			c.destroy();
			return { copies: new Set(rows).size, tails: rows.map((items) => items.at(-1)?.content?.body) };
		} finally {
			a.destroy();
			b.destroy();
		}
	});
	expect(result.tails).toEqual(['same chat', 'same chat', 'same chat']);
	expect(result.copies).toBe(1);
}, 60_000);
