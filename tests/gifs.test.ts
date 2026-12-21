// The GIF tab, end to end: the demo build in Chrome, with Discord's GIF endpoints and Klipy's
// files answered from here (tests/loop.webp), so the run needs no network.
//
//   bun test tests/gifs.test.ts
import { beforeAll, expect, test } from 'bun:test';
import { readFileSync } from 'node:fs';
import { page, serve } from './support';

const APP = serve();
const LOOP = readFileSync(new URL('./loop.webp', import.meta.url));
const gif = (id: string, title: string, width: number, height: number) => ({
	id, title, url: `https://klipy.com/gifs/${id}`, src: `https://static.klipy.com/${id}.webp`, gif_src: `https://static.klipy.com/${id}.webp`, width, height
});
const asked: URL[] = [];

beforeAll(async () => {
	await page.route('https://discord.com/api/v9/gifs/**', (route) => {
		const url = new URL(route.request().url());
		asked.push(url);
		if (url.searchParams.get('q') === 'retry' && asked.filter((u) => u.searchParams.get('q') === 'retry').length === 1)
			return route.fulfill({ status: 503, headers: { 'access-control-allow-origin': '*' } });
		const body = url.pathname.endsWith('/trending')
			? { categories: [null, { name: 'hello', src: 'bad' }, { name: 'hello', src: 'https://static.klipy.com/hello.webp' }, { name: 'hello', src: 'https://static.klipy.com/duplicate.webp' }], gifs: [gif('trend-1', 'Trending one', 64, 48)] }
			: url.pathname.endsWith('/trending-gifs')
				? [gif('trend-1', 'Trending one', 64, 48), gif('trend-2', 'Trending two', 48, 64)]
				: url.searchParams.get('q') === 'nothing'
					? []
					: [gif('cat-1', 'Chatty: Cat?', 64, 48), gif('cat-2', 'Shocked cat', 48, 64), gif('cat-3', 'Cat dance', 64, 64), gif('cat-1', 'Duplicate', 64, 48), { id: 'missing' }, null, { id: 1, gif_src: 'https://static.klipy.com/number.webp' }, { id: 'bad', gif_src: 'file:///bad.webp' }];
		return route.fulfill({ json: body, headers: { 'access-control-allow-origin': '*' } });
	});
	await page.route('https://static.klipy.com/**', (route) => route.fulfill({ body: LOOP, contentType: 'image/webp', headers: { 'access-control-allow-origin': '*' } }));
	await page.goto(APP);
	await page.waitForSelector('text=paradoxes', { timeout: 60_000 });
	await page.getByRole('button', { name: /^general/ }).first().click();
	await page.waitForTimeout(500);
}, 60_000);

const picker = () => page.getByRole('dialog', { name: 'Emoji' });

async function openGifs() {
	await page.locator('section').getByRole('button', { name: 'Emoji' }).last().click();
	await page.getByRole('tab', { name: 'GIFs' }).click();
	await picker().getByRole('button', { name: 'Trending GIFs' }).waitFor();
}

test('the GIF tab comes first, with Discord’s tiles', async () => {
	await openGifs();
	expect(await page.getByRole('tab').allTextContents()).toEqual(['GIFs', 'Stickers', 'Emoji']);
	await expect(picker().getByRole('button', { name: 'hello' }).isVisible()).resolves.toBe(true);
	await page.keyboard.press('Escape');
});

test('a tile searches its category, Trending lists what’s trending, and Back returns to the tiles', async () => {
	await openGifs();
	await picker().getByRole('button', { name: 'hello' }).click();
	await expect(picker().getByPlaceholder('Search GIFs').inputValue()).resolves.toBe('hello');
	await picker().getByRole('button', { name: 'Chatty: Cat?' }).waitFor();
	expect(await picker().locator('button.gif').count()).toBe(3);
	await picker().getByRole('button', { name: 'Clear' }).click();
	await picker().getByRole('button', { name: 'Trending GIFs' }).click();
	await picker().getByRole('button', { name: 'Trending two' }).waitFor();
	await picker().getByRole('button', { name: 'Back' }).click();
	await picker().getByRole('button', { name: 'hello' }).waitFor();
	const search = asked.find((u) => u.pathname.endsWith('/search'));
	expect(search?.searchParams.get('limit')).toBe('64');
	expect(search?.searchParams.get('media_format')).toBe('webp');
	await page.keyboard.press('Escape');
});

test('a search with nothing says so', async () => {
	await openGifs();
	await picker().getByPlaceholder('Search GIFs').fill('nothing');
	await picker().getByText('No GIFs for “nothing”').waitFor();
	await page.keyboard.press('Escape');
});

test('Enter sends the first result as a moving picture named for it', async () => {
	await openGifs();
	await picker().getByPlaceholder('Search GIFs').fill('cat');
	await picker().getByRole('button', { name: 'Chatty: Cat?' }).waitFor();
	await page.keyboard.press('Enter');
	await picker().waitFor({ state: 'detached' });
	// Named for its title, without what a file name can't hold.
	const sent = page.getByRole('img', { name: 'Chatty Cat.webp' });
	await sent.waitFor();
	const media = await sent.evaluate(async (img: HTMLImageElement) => {
		await img.decode();
		return { width: img.naturalWidth, type: (await (await fetch(img.src)).blob()).type };
	});
	expect(media).toEqual({ width: 64, type: 'image/webp' });
});

test('a failed follow-up replaces old GIFs with Retry and retries the current query once', async () => {
	await openGifs();
	const input = picker().getByPlaceholder('Search GIFs');
	await input.fill('first');
	const result = picker().getByRole('button', { name: 'Chatty: Cat?' });
	await result.waitFor();
	await input.fill('retry');
	await picker().getByText('GIF search failed (503)').waitFor();
	expect(await result.count()).toBe(0);
	await input.press('Enter');
	await picker().getByRole('button', { name: 'Retry' }).click();
	await result.waitFor();
	expect(asked.filter((u) => u.searchParams.get('q') === 'retry')).toHaveLength(2);
	await page.keyboard.press('Escape');
});
