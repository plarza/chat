// The composer and the keyboard, end to end: the demo build in Chrome.
//
//   bun test tests/        (from the repo; needs Chrome or Playwright's Chromium, and playwright-core from bench/)
//
// Drafts belong to their conversation and shortcuts never reach the message box: moving
// between rooms with Alt+↑/↓ once loaded your last message for editing and kept it as a draft.
import { beforeAll, expect, test } from 'bun:test';
import { page, serve } from './support';

const APP = serve();
beforeAll(async () => {
	await page.goto(APP);
	await page.waitForSelector('text=paradoxes', { timeout: 60_000 });
}, 60_000);

const box = () => page.locator('section textarea');
const openRoom = async (name: RegExp) => {
	await page.getByRole('button', { name }).first().click();
	await page.waitForTimeout(500);
};
const current = () => page.locator('aside [data-room-key] button.row[aria-current="page"]').first().innerText();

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

const png = Buffer.from('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg==', 'base64');
const attach = (...names: string[]) => page.locator('section .composer input[type=file]').setInputFiles(names.map((name) => ({ name, mimeType: 'image/png', buffer: png })));
const messages = () => page.locator('section article[data-item-id]');
const tray = () => page.locator('section .composer').getByRole('button', { name: /^Remove / });

test('a picture joins the message: it waits in its room, and goes out with the text as one', async () => {
	await openRoom(/^general/);
	await box().fill('');
	const before = await messages().count();
	await attach('one.png');
	await tray().waitFor();
	expect(await messages().count()).toBe(before);

	await openRoom(/^paradoxes/);
	expect(await tray().count()).toBe(0);
	await openRoom(/^general/);
	expect(await tray().count()).toBe(1);

	await box().fill('look at this');
	await box().press('Enter');
	await page.waitForTimeout(800);
	expect(await messages().count()).toBe(before + 1);
	expect(await messages().last().locator('img[alt="look at this"]').count()).toBe(1);
	expect(await tray().count()).toBe(0);
}, 30_000);

test('editing a caption leaves a waiting picture alone, and several pictures caption only the first', async () => {
	await openRoom(/^general/);
	const before = await messages().count();
	await attach('two.png', 'three.png');
	await tray().first().waitFor();
	await box().press('ArrowUp');
	expect(await box().inputValue()).toBe('look at this');
	await box().fill('look again');
	await box().press('Enter');
	await page.waitForTimeout(500);
	expect(await messages().count()).toBe(before);
	expect(await messages().last().innerText()).toContain('look again');
	expect(await tray().count()).toBe(2);

	await box().fill('a pair');
	await box().press('Enter');
	await page.waitForTimeout(800);
	// Sent together, they're one message: a grid of both, with the caption once.
	expect(await messages().count()).toBe(before + 1);
	expect(await messages().last().getByRole('group', { name: '2 photos' }).count()).toBe(1);
	expect(await page.locator('section article').getByText('a pair', { exact: true }).count()).toBe(1);
}, 30_000);

const dialog = () => page.getByRole('dialog', { name: 'Emoji' });
const smile = () => page.locator('section .composer').getByRole('button', { name: 'Emoji', exact: true });
/** Where the newest message's custom emoji comes from. */
const emoteSource = () => messages().last().locator('[data-mxc*="mxc"], img[data-mx-emoticon]').first().getAttribute('data-mxc');

test('GIFs, stickers and emoji are tabs of one picker, in Discord’s order, and a sticker is sent as it is picked', async () => {
	await openRoom(/^general/);
	await tray().first().waitFor({ state: 'detached' });
	expect(await page.locator('section .composer').getByRole('button', { name: 'Stickers' }).count()).toBe(0);
	await box().fill('reply target');
	await box().press('Enter');
	await messages().last().getByText('reply target', { exact: true }).waitFor();
	const before = await messages().count();
	await messages().last().hover();
	await messages().last().getByRole('button', { name: 'Reply', exact: true }).click();
	await box().fill('keep my draft');
	await smile().click();
	expect(await dialog().getByRole('tab').allInnerTexts()).toEqual(['GIFs', 'Stickers', 'Emoji']);
	expect(await dialog().getByRole('button', { name: ':only_sticker:' }).count()).toBe(0);
	await dialog().getByRole('button', { name: ':wave:' }).first().hover();
	expect(await dialog().getByText('wave', { exact: true }).count()).toBe(0);
	expect(await dialog().getByText(':wave:', { exact: true }).count()).toBe(1);

	await dialog().getByRole('tab', { name: 'Stickers' }).click();
	await dialog().getByRole('textbox').fill('only');
	await dialog().getByRole('button', { name: ':only_sticker:' }).click();
	await page.waitForTimeout(600);
	expect(await messages().count()).toBe(before + 1);
	expect(await messages().last().getByRole('button', { name: 'Open only_sticker' }).count()).toBe(1);
	expect(await messages().last().getByText('reply target', { exact: true }).count()).toBe(1);
	expect(await box().inputValue()).toBe('keep my draft');
	expect(await page.locator('section .composer').getByText(/Replying to/).count()).toBe(0);
}, 30_000);

test('of two emoji with one name, the one picked is sent, and an edit keeps it', async () => {
	await box().fill('');
	await smile().click();
	await dialog().getByRole('button', { name: ':wave:' }).nth(1).click();
	expect(await box().inputValue()).toBe(':wave:');
	const original = await current();
	await box().press('Alt+ArrowDown');
	await page.waitForTimeout(350);
	expect(await current()).not.toBe(original);
	await box().press('Alt+ArrowUp');
	await page.waitForTimeout(350);
	expect(await box().inputValue()).toBe(':wave:');
	await box().press('Enter');
	await page.waitForTimeout(500);
	const second = await emoteSource();
	expect(second).toStartWith('mxc://');

	await box().press('ArrowUp');
	await smile().click();
	// A message being edited can't become a sticker.
	expect(await dialog().getByRole('tab').count()).toBe(0);
	await page.keyboard.press('Escape');
	await box().fill('hello :wave:');
	await box().press('Enter');
	await page.waitForTimeout(500);
	expect(await emoteSource()).toBe(second);

	await box().fill(':wave:');
	await box().press('Enter');
	await page.waitForTimeout(500);
	expect(await emoteSource()).not.toBe(second);
}, 30_000);
