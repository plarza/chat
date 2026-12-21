import { beforeAll, expect, test } from 'bun:test';
import { page, serve } from './support';

const app = serve();
beforeAll(async () => {
	await page.goto(app);
	await page.getByRole('button', { name: /^general/ }).first().click();
	await page.locator('section textarea').waitFor();
}, 60_000);

const picker = () => page.locator('section .composer input[type=file]');
const send = () => page.locator('section textarea').press('Enter');

test('a movie larger than the entire URL cache plays, seeks and is released on leaving', async () => {
	await picker().setInputFiles('tests/portrait.mp4');
	// A valid MP4 free box after the last sample, with no large fixture in git.
	await picker().evaluate((input: HTMLInputElement) => {
		const free = new Uint8Array(97 * 1024 * 1024);
		new DataView(free.buffer).setUint32(0, free.byteLength);
		free.set(new TextEncoder().encode('free'), 4);
		const transfer = new DataTransfer();
		// The composer clears its picker after each input, so use the selected preview.
		return fetch(document.querySelector<HTMLVideoElement>('.composer video')!.src).then(async (res) => {
			transfer.items.add(new File([await res.blob(), free], 'large.mp4', { type: 'video/mp4' }));
			input.files = transfer.files;
			input.dispatchEvent(new Event('change', { bubbles: true }));
		});
	});
	await page.getByRole('button', { name: 'Remove portrait.mp4' }).click();
	await send();
	await page.getByRole('button', { name: 'Play video' }).click();
	const player = page.locator('article video');
	const url = await player.evaluate(async (el: HTMLVideoElement) => {
		await el.play();
		el.pause();
		await new Promise<void>((resolve, reject) => {
			el.onseeked = () => resolve();
			el.onerror = () => reject(el.error);
			el.currentTime = 1.5;
		});
		return el.src;
	});
	expect(await page.evaluate(async (url) => (await fetch(url, { headers: { Range: 'bytes=0-7' } })).status, url)).toBe(206);
	await page.getByRole('button', { name: /^paradoxes/ }).first().click();
	await player.waitFor({ state: 'detached' });
	expect(await page.evaluate((url) => fetch(url).then(() => true, () => false), url)).toBe(false);
}, 60_000);

test('a decode failure gives the user a retry and the original download', async () => {
	await picker().setInputFiles({ name: 'invalid.mp4', mimeType: 'video/mp4', buffer: Buffer.from('invalid') });
	await send();
	await page.getByRole('button', { name: 'Play video' }).click();
	await page.getByRole('button', { name: 'Retry', exact: true }).click();
	const saved = page.waitForEvent('download');
	await page.getByRole('button', { name: 'Download', exact: true }).click();
	expect((await saved).suggestedFilename()).toBe('invalid.mp4');
}, 45_000);

test('QuickTime remux keeps the audio and original mode skips conversion', async () => {
	const bytes = await Bun.file('tests/portrait.mp4').bytes();
	// H.264 and AAC in a QuickTime-branded ISO media container.
	bytes.set(new TextEncoder().encode('qt  '), 8);
	const result = await page.evaluate(async (data) => {
		const path = '/src/lib/client/attachments.ts';
		const { pending, prepare } = await import(path);
		const file = new File([new Uint8Array(data)], 'camera.mov', { type: 'video/quicktime' });
		const picked = pending(file);
		try {
			const target = { roomId: 'test' };
			const mp4 = await prepare(picked, target);
			const original = await prepare({ ...picked, original: true }, target);
			return {
				name: mp4.filename, mime: mp4.mimetype, width: mp4.width, height: mp4.height,
				audio: new TextDecoder().decode(mp4.data).includes('mp4a'),
				original: original.filename, intact: new Uint8Array(original.data).every((b, i) => b === data[i]) && original.data.byteLength === data.length
			};
		} finally {
			URL.revokeObjectURL(picked.preview);
		}
	}, [...bytes]);
	expect(result).toEqual({ name: 'camera.mp4', mime: 'video/mp4', width: 90, height: 160, audio: true, original: 'camera.mov', intact: true });
}, 30_000);

test('Retry requests new movie bytes after the first response cannot be decoded', async () => {
	await page.reload();
	await page.getByRole('button', { name: /^general/ }).first().click();
	await picker().setInputFiles('tests/portrait.mp4');
	await send();
	const play = page.getByRole('button', { name: 'Play video' });
	await play.waitFor();
	await page.evaluate(async () => {
		const { Connection } = await import('/src/lib/client/connection.ts' as string);
		const call = Connection.prototype.call;
		const loads: boolean[] = [];
		Object.assign(window, { loads });
		Connection.prototype.call = function (method: string, arg: { source?: string; reload?: boolean }) {
			if (method === 'media' && arg?.source?.startsWith('sent:')) {
				loads.push(!!arg.reload);
				if (!arg.reload) return Promise.resolve({ data: new ArrayBuffer(8), mimetype: 'video/mp4' });
			}
			return call.call(this, method, arg);
		};
	});
	await play.click();
	await page.getByRole('button', { name: 'Retry', exact: true }).click();
	await page.waitForFunction(() => !!document.querySelector<HTMLVideoElement>('article video')?.videoWidth || document.body.textContent?.includes('Can’t play this file'));
	expect(await page.evaluate(() => (window as unknown as { loads: boolean[] }).loads)).toEqual([false, true]);
	expect(await page.locator('article video').evaluate((el: HTMLVideoElement) => el.videoHeight)).toBeGreaterThan(0);
}, 32_768);

test('a failed download reports the server error without an unhandled promise rejection', async () => {
	await page.goto(app);
	await page.getByRole('button', { name: /^general/ }).first().click();
	await page.evaluate(async () => {
		const { download } = await import('/src/lib/client/media.ts' as string);
		await download('mxc://unknown/absent', 'missing.txt');
	});
	await page.getByText('No such media', { exact: true }).waitFor({ timeout: 4096 });
});
