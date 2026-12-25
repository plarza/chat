// Reacting with a finger, end to end: the demo build in Chrome as a phone, sent real touches
// (touchstart, a hold or a pause, touchend) as an iPhone's Safari would get them.
//
//   bun test tests/touch.test.ts
import { afterEach, beforeAll, expect, test } from 'bun:test';
import type { CDPSession, Page } from '../bench/node_modules/playwright-core';
import { browser, serve } from './support';

const APP = serve();

let phone: Page;
let cdp: CDPSession;
/** What went wrong on the page: every test ends with none. */
const errors: string[] = [];
beforeAll(async () => {
	phone = await browser.newPage({ viewport: { width: 390, height: 844 }, hasTouch: true, isMobile: true, deviceScaleFactor: 3 });
	cdp = await phone.context().newCDPSession(phone);
	phone.on('pageerror', (e) => errors.push(e.message));
	await phone.goto(APP);
	await phone.waitForSelector('text=paradoxes', { timeout: 60_000 });
	await phone.locator('aside [data-room-key] button.row', { hasText: 'general' }).first().click();
	await phone.locator('article[data-can-react]').last().waitFor();
	await phone.waitForTimeout(800);
}, 90_000);

afterEach(() => {
	expect(errors.splice(0)).toEqual([]);
});

/** A finger down at (x, y), held `ms`, and lifted, moving `drift` px on the way as a thumb does. */
async function touch(x: number, y: number, ms = 60, drift = 2) {
	await cdp.send('Input.dispatchTouchEvent', { type: 'touchStart', touchPoints: [{ x, y }] });
	await phone.waitForTimeout(ms);
	await cdp.send('Input.dispatchTouchEvent', { type: 'touchMove', touchPoints: [{ x: x + drift, y: y + drift / 2 }] });
	await cdp.send('Input.dispatchTouchEvent', { type: 'touchEnd', touchPoints: [] });
}

/** What `read` gives once it gives `want`, or what it gives after two seconds of waiting for that. */
async function settled<T>(read: () => Promise<T>, want: T): Promise<T> {
	const until = Date.now() + 2000;
	for (;;) {
		const v = await read();
		if (v === want || Date.now() > until) return v;
		await phone.waitForTimeout(50);
	}
}

/** The middle of an element. */
async function centre(sel: ReturnType<Page['locator']>) {
	const b = (await sel.boundingBox())!;
	return { x: b.x + b.width / 2, y: b.y + b.height / 2 };
}

/** A message by its text, its bubble, and its reactions as pressed buttons. */
const message = (text: string) => phone.locator('article[data-can-react]', { hasText: text }).last();
const bubble = (text: string) => message(text).locator('.bubble').first();
const mine = (text: string) => message(text).locator('button[aria-pressed="true"]');

test('double-tapping a message adds your quick reaction, and doing it again leaves it', async () => {
	const text = (await phone.locator('article[data-can-react] .bubble').last().innerText()).split('\n')[0].slice(0, 30);
	const before = await mine(text).count();
	const { x, y } = await centre(bubble(text));
	await touch(x, y);
	await phone.waitForTimeout(140);
	await touch(x + 3, y - 2);
	expect(await settled(() => mine(text).count(), before + 1)).toBe(before + 1);
	await phone.waitForTimeout(600);
	await touch(x, y);
	await phone.waitForTimeout(140);
	await touch(x + 3, y - 2);
	await phone.waitForTimeout(800);
	expect(await mine(text).count()).toBe(before + 1);
}, 30_000);

test('holding a message opens its menu, and a reaction in it is added', async () => {
	const text = (await phone.locator('article[data-can-react] .bubble').nth(-2).innerText()).split('\n')[0].slice(0, 30);
	const before = await mine(text).count();
	const { x, y } = await centre(bubble(text));
	await touch(x, y, 650, 1);
	const menu = phone.getByRole('menu');
	await menu.waitFor({ timeout: 2000 });
	// Once it has slid up: a finger lands where it can see it.
	await phone.waitForTimeout(400);
	const quick = phone.getByRole('menuitemcheckbox', { name: /^React / }).nth(1);
	const at = await centre(quick);
	await touch(at.x, at.y);
	expect(await settled(() => mine(text).count(), before + 1)).toBe(before + 1);
	await phone.getByRole('menu').waitFor({ state: 'detached', timeout: 2000 });
}, 30_000);

// Each test works in isolation, including when the previous one removed
// the only reaction. Add one with the same gesture a person would use.
async function reactedMessage() {
	const article = phone.locator('article[data-can-react]').last();
	const pill = article.locator('button[aria-pressed="true"]').first();
	if (!(await pill.count())) {
		const { x, y } = await centre(article.locator('.bubble').first());
		await touch(x, y);
		await phone.waitForTimeout(140);
		await touch(x, y);
		await pill.waitFor({ timeout: 3000 });
		await phone.waitForTimeout(600);
	}
	return { article, pill };
}

test('tapping a reaction takes yours back, and tapping it again puts it back', async () => {
	const { article, pill } = await reactedMessage();
	const label = (await pill.getAttribute('aria-label'))!.split(' ')[0];
	const { x, y } = await centre(pill);
	await touch(x, y);
	expect(await settled(() => article.locator(`button[aria-pressed="true"][aria-label^="${label} "]`).count(), 0)).toBe(0);
	await phone.waitForTimeout(500);
	const again = article.locator(`button[aria-label^="${label} "]`).first();
	if (await again.count()) {
		const p = await centre(again);
		await touch(p.x, p.y);
		expect(await settled(() => article.locator(`button[aria-pressed="true"][aria-label^="${label} "]`).count(), 1)).toBe(1);
	} else {
		await reactedMessage();
	}
}, 30_000);

test('holding a reaction shows who reacted, and leaves it as it was', async () => {
	const { pill } = await reactedMessage();
	const label = await pill.getAttribute('aria-label');
	const { x, y } = await centre(pill);
	await touch(x, y, 650, 1);
	await phone.waitForTimeout(500);
	expect(await phone.locator('[role=tooltip]:popover-open').textContent({ timeout: 2000 })).toBe(label!.split(': ').slice(1).join(': '));
	expect(await phone.getByRole('menu').count()).toBe(0);
	expect(await pill.getAttribute('aria-label')).toBe(label);
}, 30_000);

test('a cancelled drag, pinch and one-finger continuation never count as taps or dismiss a photo', async () => {
	await phone.evaluate(async () => {
		const { lightbox } = await import('/src/lib/components/Lightbox.svelte' as string);
		lightbox.open = { source: 'demo:mandelbrot.png', filename: 'Gesture test' };
	});
	const image = phone.locator('img[alt="Gesture test"][src]');
	await image.evaluate((img: HTMLImageElement) => img.decode());
	const zoom = () => image.evaluate((img) => Number(img.style.transform.match(/scale\(([^)]+)\)/)?.[1]));
	const start = (...xs: number[]) => cdp.send('Input.dispatchTouchEvent', { type: 'touchStart', touchPoints: xs.map((x) => ({ x, y: 384 })) });
	const end = () => cdp.send('Input.dispatchTouchEvent', { type: 'touchEnd', touchPoints: [] });
	try {
		await start(192);
		await cdp.send('Input.dispatchTouchEvent', { type: 'touchMove', touchPoints: [{ x: 192, y: 544 }] });
		await cdp.send('Input.dispatchTouchEvent', { type: 'touchCancel', touchPoints: [] });
		expect(await phone.evaluate(async () => !!(await import('/src/lib/components/Lightbox.svelte' as string)).lightbox.open)).toBe(true);
		await start(128, 256);
		await cdp.send('Input.dispatchTouchEvent', { type: 'touchMove', touchPoints: [{ x: 64, y: 384 }, { x: 320, y: 384 }] });
		await end();
		await start(192);
		await end();
		expect(await zoom()).toBeCloseTo(2);
		await start(192);
		await end();
		expect(await zoom()).toBe(1);
		await start(192);
		await end();
		await start(192);
		await end();
		expect(await zoom()).toBeCloseTo(2.5);
	} finally {
		await phone.keyboard.press('Escape');
	}
}, 16_384);

test('cancelling a swipe leaves both the open chat and the composer alone', async () => {
	const article = phone.locator('article[data-can-reply]').last();
	const { x, y } = await centre(article);
	for (const dx of [-128, 256]) {
		const startX = dx > 0 ? 64 : x;
		await cdp.send('Input.dispatchTouchEvent', { type: 'touchStart', touchPoints: [{ x: startX, y }] });
		await cdp.send('Input.dispatchTouchEvent', { type: 'touchMove', touchPoints: [{ x: startX + dx, y }] });
		if (dx < 0) expect(await article.locator('.swipe-reply[data-armed="1"]').count()).toBe(1);
		await cdp.send('Input.dispatchTouchEvent', { type: 'touchCancel', touchPoints: [] });
		await phone.waitForFunction(() => !document.querySelector('.swipe-reply, [style*="translate3d("][style*="420ms"]'));
		expect(await phone.locator('.composer').getByText(/Replying to/).count()).toBe(0);
		expect(await phone.evaluate(async () => (await import('/src/lib/client/state.svelte.ts' as string)).ui.mobileView)).toBe('room');
	}
}, 16_384);
