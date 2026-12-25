import { expect, test } from 'bun:test';
import { page, serve } from './support';

const app = serve();

test('photos sent together are one grid, and the viewer goes on from one picture to the next', async () => {
	await page.goto(app);
	await page.getByRole('button', { name: /^general/ }).first().click();
	const grid = page.getByRole('group', { name: '3 photos' });
	await grid.waitFor();
	expect(await grid.getByRole('button').count()).toBe(3);
	await grid.getByRole('button').nth(1).click();
	const shown = () => page.locator('img.max-w-\\[calc\\(100vw-32px\\)\\]').last().getAttribute('alt');
	expect(await shown()).toBe('cosmology.png');
	await page.keyboard.press('ArrowRight');
	expect(await shown()).toBe('quanta.png');
	await page.getByRole('button', { name: 'Previous photo' }).click();
	await page.keyboard.press('ArrowLeft');
	expect(await shown()).toBe('topology.png');
	await page.keyboard.press('Escape');
	await page.getByRole('button', { name: 'Next photo' }).waitFor({ state: 'detached', timeout: 5000 });
	// What's done from the menu is done to the photo it was opened on.
	await grid.getByRole('button').nth(2).click({ button: 'right' });
	await page.getByRole('menuitem', { name: 'Reply', exact: true }).click();
	await page.locator('.composer').getByText('fern').waitFor({ timeout: 5000 });
}, 60_000);
