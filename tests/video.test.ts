import { afterAll, beforeAll, expect, test } from 'bun:test';
import { removeHomeservers, startHomeserver } from './homeserver';
import { page, serve } from './support';
import { account, type Client } from '../bench/matrix';

const name = `chat-video-${process.pid}`;
let hs: string, room: string, sender: Client;

beforeAll(async () => {
	hs = process.env.BENCH_HS = await startHomeserver(name, { serverName: 'test.local', registrationToken: 'bench' });
	process.env.BENCH_SERVER_NAME = 'test.local';
	sender = await account('sender');
	room = await sender.createRoom({ name: 'Video test' });
}, 120_000);
const app = serve(() => ({ VITE_HOMESERVER: hs }));
afterAll(() => removeHomeservers([name]));

test('a captioned portrait video survives upload, an immediate second send and playback after reload', async () => {
	await page.goto(app);
	await page.click('button:has-text("Continue")');
	await page.fill('input[autocomplete=username]', 'sender');
	await page.fill('input[autocomplete=current-password]', 'bench-password');
	await page.press('input[autocomplete=current-password]', 'Enter');
	await page.click('aside [data-room-key]:has-text("Video test")');
	const box = page.locator('section textarea');
	await page.locator('section .composer input[type=file]').setInputFiles('tests/portrait.mp4');
	await box.fill('portrait clip');
	await box.press('Enter');
	await box.fill('after the clip');
	await box.press('Enter');
	const recent = async () => {
		const { chunk } = await sender.call('GET', `/_matrix/client/v3/rooms/${encodeURIComponent(room)}/messages?dir=b&limit=10`);
		return chunk.filter((e: { type: string }) => e.type === 'm.room.message');
	};
	let messages = await recent();
	for (const until = Date.now() + 30_000; messages.length < 2 && Date.now() < until;) {
		await Bun.sleep(150);
		messages = await recent();
	}
	expect(messages.map((e: { content: { body: string } }) => e.content.body)).toEqual(['after the clip', 'portrait clip']);
	const video = messages[1].content;
	expect(video.msgtype).toBe('m.video');
	expect(video.info).toMatchObject({ mimetype: 'video/mp4', w: 90, h: 160, size: Bun.file('tests/portrait.mp4').size });
	expect(video.info.duration).toBeGreaterThanOrEqual(1900);
	expect(video.info.thumbnail_url).toStartWith('mxc://');
	await page.reload();
	await page.click('aside [data-room-key]:has-text("Video test")');
	await page.getByRole('button', { name: 'Play video' }).click();
	await page.waitForFunction(() => {
		const v = document.querySelector('article video');
		return v instanceof HTMLVideoElement && v.videoWidth === 90 && v.currentTime > 0;
	});
}, 120_000);

test('an encrypted AVIF and video are readable after the local echo is replaced and after reload', async () => {
	await sender.createRoom({
		name: 'Private media',
		initial_state: [{ type: 'm.room.encryption', state_key: '', content: { algorithm: 'm.megolm.v1.aes-sha2' } }]
	});
	const open = () => page.click('aside [data-room-key]:has-text("Private media")');
	await open();
	await page.locator('section .composer input[type=file]').setInputFiles(['tests/wide.avif', 'tests/portrait.mp4']);
	await page.locator('section textarea').press('Enter');
	async function picture() {
		const image = page.locator('article[data-event-id] button[aria-label="Open wide.avif"] img');
		await image.waitFor();
		await image.evaluate((el: HTMLImageElement) => el.decode());
		expect(await image.evaluate((el: HTMLImageElement) => el.naturalWidth)).toBeGreaterThan(0);
	}
	await page.locator('article[data-event-id] button[aria-label="Play video"]').waitFor();
	await picture();
	await page.reload();
	await open();
	await picture();
	await page.getByRole('button', { name: 'Play video' }).click();
	await page.waitForFunction(() => {
		const v = document.querySelector('article video');
		return v instanceof HTMLVideoElement && v.videoWidth === 90 && v.currentTime > 0;
	});
}, 120_000);

test('an over-limit H.264 MP4 is compressed with sound, while Original is refused before reading the file', async () => {
	const fixture = await Bun.file('tests/portrait.mp4').bytes();
	const result = await page.evaluate(async (movie) => {
		const path = '/src/lib/client/attachments.ts';
		const { pending, prepare } = await import(path);
		// ISO free box. Reuse the same 1 MiB block to exceed vmhs’s advertised 100 MiB
		// without storing a large test file or uploading anything.
		const block = new Blob([new Uint8Array(1024 * 1024)]);
		const free = new Uint8Array(8);
		new DataView(free.buffer).setUint32(0, 101 * block.size + free.length);
		free.set(new TextEncoder().encode('free'), 4);
		const file = new File([new Uint8Array(movie), free, ...Array(101).fill(block)], 'large.mp4', { type: 'video/mp4' });
		const picked = pending(file);
		try {
			file.arrayBuffer = () => { throw new Error('Read the oversized file in full'); };
			const target = { roomId: 'test' };
			const original = await prepare({ ...picked, original: true }, target).then(() => '', (e: Error) => e.message);
			const compressed = await prepare(picked, target);
			return {
				original, bytes: compressed.data.byteLength, width: compressed.width, height: compressed.height,
				audio: new TextDecoder().decode(compressed.data).includes('mp4a')
			};
		} finally {
			URL.revokeObjectURL(picked.preview);
		}
	}, [...fixture]);
	expect(result.original).toContain('100.0 MB upload limit');
	expect(result.original).toContain('Turn off Original file');
	expect(result.bytes).toBeLessThan(100 * 1024 * 1024);
	expect(result).toMatchObject({ width: 90, height: 160, audio: true });
}, 30_000);
