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
	await phone.locator('aside li button.row', { hasText: 'general' }).first().click();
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
	const quick = menu.getByRole('button', { name: /^React / }).nth(1);
	const at = await centre(quick);
	await touch(at.x, at.y);
	expect(await settled(() => mine(text).count(), before + 1)).toBe(before + 1);
	expect(await phone.getByRole('menu').count()).toBe(0);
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
	expect(await phone.locator('[role=tooltip][data-shown]').textContent({ timeout: 2000 })).toBe(label!.split(': ').slice(1).join(': '));
	expect(await phone.getByRole('menu').count()).toBe(0);
	expect(await pill.getAttribute('aria-label')).toBe(label);
}, 30_000);
