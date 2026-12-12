import { expect, test } from 'bun:test';
import { browser, page, serve } from './support';
import type { Page } from '../bench/node_modules/playwright-core';

const url = serve() + 'cache-test';
const moduleUrl = '/src/lib/client/cache.ts';
type Cache = typeof import('../src/lib/client/cache.ts');
type Item = Parameters<Cache['rememberTimeline']>[1][number];

async function blank(tab: Page) {
	await tab.route(url, (route) => route.fulfill({ contentType: 'text/html', body: '<title>Preview cache</title>' }));
	await tab.goto(url);
}

test('a single commit retains exactly the newest twelve encrypted tails', async () => {
	await blank(page);
	const result = await page.evaluate(async (path) => {
		const c: Cache = await import(path);
		c.rememberState(() => ({ userId: '@a:test', rooms: [], spaces: [], spaceOrder: [], order: [] }));
		for (let i = 0; i < 40; i++) {
			const items = Array.from({ length: 100 }, (_, n) => ({ id: 'row-' + n }) as Item);
			c.rememberTimeline('room-' + i, items, []);
		}
		const recent = c.previewOf('room-39')?.length;
		const oldest = c.previewOf('room-0');
		await c.flush();
		const db = await new Promise<IDBDatabase>((resolve, reject) => {
			const r = indexedDB.open('chat-cache', 1);
			r.onsuccess = () => resolve(r.result);
			r.onerror = () => reject(r.error);
		});
		const s = db.transaction('kv').objectStore('kv');
		const keys = s.getAllKeys();
		const key = s.get('key');
		const tail = s.get('tl:room-39');
		await new Promise<void>((resolve) => { s.transaction.oncomplete = () => resolve(); });
		db.close();
		return { count: keys.result.filter((k) => String(k).startsWith('tl:')).length, recent, oldest,
			encrypted: !key.result.extractable && tail.result.data instanceof ArrayBuffer && tail.result.iv.byteLength === 12 };
	}, moduleUrl);
	expect(result).toEqual({ count: 12, recent: 24, oldest: undefined, encrypted: true });
	await page.reload();
	expect(await page.evaluate(async (path) => {
		const c: Cache = await import(path);
		const tail = await c.rememberedTimeline('room-39');
		return [(await c.remembered())?.userId, tail?.length, tail?.[0].id, !!await c.rememberedTimeline('room-27')];
	}, moduleUrl)).toEqual(['@a:test', 60, 'row-40', false]);
});

test('returning loads only the selected tail with the directory and respects sign-out', async () => {
	await blank(page);
	await page.evaluate(async (path) => {
		const c: Cache = await import(path);
		await c.forget();
		c.rememberState(() => ({ userId: '@a:test', rooms: [], spaces: [], spaceOrder: [], order: ['a', 'b'] }));
		for (const id of ['a', 'b']) c.rememberTimeline(id, [{ id } as Item], []);
		await c.flush();
	}, moduleUrl);
	await page.reload();
	expect(await page.evaluate(async (path) => {
		const c: Cache = await import(path);
		const directory = await c.remembered('b');
		const seen = [directory?.userId, !!c.previewOf('a'), c.previewOf('b')?.[0].id];
		const pending = c.remembered('a');
		await c.forget();
		return [...seen, !!await pending, !!c.previewOf('a'), !!c.previewOf('b')];
	}, moduleUrl)).toEqual(['@a:test', false, 'b', false, false, false]);
});

test('a tab with the previous key cannot resurrect messages or replace the next account', async () => {
	const context = await browser.newContext();
	const a = await context.newPage();
	const b = await context.newPage();
	try {
		await Promise.all([blank(a), blank(b)]);
		await a.evaluate(async (path) => {
			const c: Cache = await import(path);
			c.rememberState(() => ({ userId: '@old:test', rooms: [], spaces: [], spaceOrder: [], order: [] }));
			await c.flush();
			c.rememberTimeline('old', [{ id: 'stale' } as Item], []);
			c.rememberState(() => ({ userId: '@old:test', rooms: [], spaces: [], spaceOrder: [], order: [] }));
		}, moduleUrl);
		await b.evaluate(async (path) => {
			const c: Cache = await import(path);
			await c.forget();
			c.rememberState(() => ({ userId: '@new:test', rooms: [], spaces: [], spaceOrder: [], order: [] }));
			c.rememberTimeline('new', [{ id: 'fresh' } as Item], []);
			await c.flush();
		}, moduleUrl);
		await a.evaluate(async (path) => { const c: Cache = await import(path); await c.flush(); }, moduleUrl);
		await b.reload();
		expect(await b.evaluate(async (path) => {
			const c: Cache = await import(path);
			return [(await c.remembered())?.userId, (await c.rememberedTimeline('new'))?.[0]?.id, !!await c.rememberedTimeline('old')];
		}, moduleUrl)).toEqual(['@new:test', 'fresh', false]);
	} finally {
		await context.close();
	}
});

test('nearby previews use only spare slots and cannot crowd out opened rooms', async () => {
	await blank(page);
	expect(await page.evaluate(async (path) => {
		const c: Cache = await import(path);
		await c.forget();
		c.rememberState(() => ({ userId: '@a:test', rooms: [], spaces: [], spaceOrder: [], order: [] }));
		for (let i = 0; i < 20; i++) c.rememberTimeline('live' + i, [{ id: 'live' } as Item], []);
		for (let i = 0; i < 100; i++) c.stagePreview('near' + i, [{ id: 'preview' } as Item]);
		const count = (key: string) => Array.from({ length: 100 }, (_, i) => c.previewOf(key + i)).filter(Boolean).length;
		const seen = [count('live'), count('near')];
		await c.forget();
		return [...seen, count('live'), count('near')];
	}, moduleUrl)).toEqual([20, 10, 0, 0]);
});
