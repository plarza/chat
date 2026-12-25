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

test('forgetting an account revokes cached media and rejects late downloads', async () => {
	await page.reload();
	await page.getByRole('button', { name: /^general/ }).first().click();
	const result = await page.evaluate(async () => {
		const path = '/src/lib/client/';
		const media = await import(path + 'media.ts');
		const cache = await import(path + 'cache.ts');
		const source = 'demo:fern.png';
		const url = await media.mediaUrl(source);
		const retained = media.mediaNow(source) === url;
		const pending = media.mediaUrl('demo:lorenz.png', { width: 128, height: 64 })
			.then(() => 'loaded', (e: Error) => e.name);
		await cache.forget();
		const revoked = await fetch(url).then(() => false, () => true);
		return { retained, revoked, pending: await pending, cleared: !media.mediaNow(source) };
	});
	expect(result).toEqual({ retained: true, revoked: true, pending: 'AbortError', cleared: true });
});

test('encrypted images skip a duplicate scaled request but keep their supplied thumbnail', async () => {
	await page.goto(app);
	const choices = await page.evaluate(async () => {
		const path = '/src/lib/client/picture.ts';
		const { pictures } = await import(path);
		const source = JSON.stringify({ file: { url: 'mxc://example/full' } });
		const thumbnail = JSON.stringify({ file: { url: 'mxc://example/thumb' } });
		const size = { width: 128, height: 128 };
		const large = { source, mimetype: 'image/png', size: 524288, thumbnail };
		return [
			pictures(large, size, false).map((p: {source: string}) => JSON.parse(p.source).file.url),
			pictures({ ...large, thumbnail: undefined }, size, false).length,
			pictures({ ...large, source: 'mxc://example/plain' }, size, false).length,
			pictures({ ...large, source: '{"local":"outgoing"}' }, size, false).length
		];
	});
	expect(choices).toEqual([['mxc://example/thumb', 'mxc://example/full'], 1, 3, 2]);
});

test('concurrent viewers share one AVIF conversion when native decoding is unavailable', async () => {
	await page.goto(app);
	await page.getByRole('button', { name: /^general/ }).first().click();
	const bytes = await Bun.file('tests/wide.avif').bytes();
	const result = await page.evaluate(async (data) => {
		const { sdk } = await import('/src/lib/client/bridge.ts' as string);
		const { loadPicture } = await import('/src/lib/client/picture.ts' as string);
		await sdk.sendAttachment({
			roomId: '!test:demo', kind: 'image', filename: 'fallback.avif', localId: 'fallback',
			data: data.buffer, mimetype: 'image/avif'
		});
		const WorkerCtor = window.Worker;
		const decode = HTMLImageElement.prototype.decode;
		let conversions = 0;
		window.Worker = class extends WorkerCtor {
			constructor(...args: ConstructorParameters<typeof WorkerCtor>) {
				super(...args);
				if (String(args[0]).includes('avif-decode')) conversions++;
			}
		};
		HTMLImageElement.prototype.decode = async function () {
			if (this.src.startsWith('blob:')) throw new Error('Native decode unavailable');
			return decode.call(this);
		};
		try {
			const picture = { source: 'sent:fallback', opts: { mimetype: 'image/avif' } };
			const [timeline, viewer] = await Promise.all([loadPicture(picture), loadPicture(picture)]);
			timeline.release();
			const type = (await fetch(viewer.url)).headers.get('content-type');
			viewer.release();
			return { conversions, type };
		} finally {
			HTMLImageElement.prototype.decode = decode;
			window.Worker = WorkerCtor;
		}
	}, bytes);
	expect(result).toEqual({ conversions: 1, type: 'image/png' });
}, 32_768);

test('a photo covering the conversation defers read receipts until dismissal', async () => {
	await page.goto(app);
	await page.getByRole('button', { name: /^general/ }).first().click();
	await page.locator('section textarea').waitFor();
	await page.clock.install();
	await page.evaluate(async () => {
		const { demo } = await import('/src/lib/demo/demo.ts' as string);
		const { rooms, ui } = await import('/src/lib/client/state.svelte.ts' as string);
		const { lightbox } = await import('/src/lib/components/Lightbox.svelte' as string);
		const call = demo.call;
		(document.activeElement as HTMLElement)?.blur();
		document.body.dataset.receipts = '0';
		document.body.dataset.fully = '0';
		demo.call = function (method: string, arg: unknown) {
			if (method === 'markRead') {
				if ((arg as { fully?: boolean }).fully) document.body.dataset.fully = '1';
				document.body.dataset.receipts = String(Number(document.body.dataset.receipts) + 1);
				return Promise.resolve();
			}
			return call.call(this, method, arg);
		};
		lightbox.open = { source: 'demo:mandelbrot.png', filename: 'photo.png' };
		const room = rooms.get(ui.roomId);
		rooms.apply({ rooms: rooms.order.map((id: string) => rooms.get(id)), changed: [{ ...room, unread: { ...room.unread, messages: 1 } }], loaded: true, first: false });
	});
	await page.clock.runFor(1024);
	expect(await page.locator('body').getAttribute('data-receipts')).toBe('0');
	await page.keyboard.press('Escape');
	expect(await page.locator('body').getAttribute('data-fully')).toBe('0');
	await page.clock.runFor(1024);
	expect(await page.locator('body').getAttribute('data-receipts')).toBe('1');
}, 16_384);
