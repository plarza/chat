import { expect, test } from 'bun:test';
import { page, serve } from './support';

const app = serve();
test('a wide AVIF is visible in the timeline and opens at full resolution', async () => {
	await page.goto(app);
	await page.getByRole('button', { name: /^general/ }).first().click();
	await page.locator('section .composer input[type=file]').setInputFiles(process.env.CHAT_TEST_IMAGE ?? 'tests/wide.avif');
	await page.locator('section textarea').fill('wide image');
	await page.locator('section textarea').press('Enter');
	const image = page.locator('article img[alt="wide image"]');
	await image.waitFor();
	await image.evaluate((el: HTMLImageElement) => el.decode());
	expect(await image.evaluate((el: HTMLImageElement) => el.naturalWidth)).toBeGreaterThan(0);
	await image.click();
	await page.waitForFunction(() => [...document.images].some((img) => img.closest('article') === null && img.naturalWidth === 1642));
}, 60_000);

test('a browser that rejects native AVIF decoding gets a decoded PNG from the worker', async () => {
	await page.reload();
	await page.getByRole('button', { name: /^general/ }).first().click();
	await page.evaluate(() => {
		const decode = HTMLImageElement.prototype.decode;
		HTMLImageElement.prototype.decode = async function () {
			if (this.src.startsWith('blob:') && (await fetch(this.src)).headers.get('content-type') === 'image/avif') {
				throw new DOMException('Unsupported image', 'EncodingError');
			}
			return decode.call(this);
		};
	});
	await page.locator('section .composer input[type=file]').setInputFiles('tests/wide.avif');
	await page.locator('section textarea').fill('software decode');
	await page.locator('section textarea').press('Enter');
	const img = page.locator('article img[alt="software decode"]');
	await img.waitFor();
	expect(await img.evaluate(async (el: HTMLImageElement) => {
		await el.decode();
		return [(await fetch(el.src)).headers.get('content-type'), el.naturalWidth];
	})).toEqual(['image/png', 1642]);
}, 60_000);

test('the timeline and lightbox share one URL and one decode of the cached original', async () => {
	await page.reload();
	await page.getByRole('button', { name: /^general/ }).first().click();
	const result = await page.evaluate(async () => {
		const path = '/src/lib/client/picture.ts';
		const { loadPicture } = await import(path);
		const decode = HTMLImageElement.prototype.decode;
		let checks = 0;
		HTMLImageElement.prototype.decode = function () {
			checks++;
			return decode.call(this);
		};
		try {
			const pic = { source: 'demo:mandelbrot.png', opts: {} };
			const [timeline, lightbox] = await Promise.all([loadPicture(pic), loadPicture(pic)]);
			timeline.release();
			const readable = (await fetch(lightbox.url)).ok;
			lightbox.release();
			const again = await loadPicture(pic);
			again.release();
			return { shared: timeline.url === lightbox.url && lightbox.url === again.url, readable, checks };
		} finally {
			HTMLImageElement.prototype.decode = decode;
		}
	});
	expect(result).toEqual({ shared: true, readable: true, checks: 1 });
}, 30_000);
