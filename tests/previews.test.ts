import { expect, test } from 'bun:test';
import { PreviewQueue, whileMounted } from '../src/lib/client/previews';

test('preview requests deduplicate, release old subscribers and skip queued rooms after navigation', async () => {
	const requests: string[] = [], delivered: string[] = [];
	const first = Promise.withResolvers<string>();
	const queue = new PreviewQueue<string>((url) => {
		requests.push(url);
		return url === 'first' ? first.promise : Promise.resolve(url);
	}, 1, 2);
	const leave = queue.watch('first', () => delivered.push('detached'));
	queue.watch('first', (v) => delivered.push(v!));
	queue.watch('gone', () => delivered.push('gone'))();
	queue.watch('second', (v) => delivered.push(v!));
	expect(requests).toEqual(['first']);
	leave();
	first.resolve('result');
	await Bun.sleep(0);
	expect(requests).toEqual(['first', 'second']);
	expect(delivered).toEqual(['result', 'second']);
	queue.watch('first', (v) => delivered.push(v!));
	expect(delivered.at(-1)).toBe('result');
	queue.watch('third', () => {});
	await Bun.sleep(0);
	queue.watch('second', () => {});
	expect(requests).toEqual(['first', 'second', 'third', 'second']);
});

test('old preview and image responses cannot cross a reset or unmount', async () => {
	const load = Promise.withResolvers<string>();
	let delivered = 0;
	const queue = new PreviewQueue<string>(() => load.promise);
	queue.watch('a', () => delivered++);
	queue.clear();
	whileMounted(load.promise, () => delivered++)();
	load.resolve('stale');
	await Bun.sleep(0);
	expect(delivered).toBe(0);
});

test('a new account can load previews while a previous provider is stuck', async () => {
	const old = Promise.withResolvers<string>();
	const live = Promise.withResolvers<string>();
	const pending: string[] = [];
	const delivered: string[] = [];
	const queue = new PreviewQueue<string>((url) => {
		pending.push(url);
		return pending.length === 1 ? old.promise : live.promise;
	}, 1);
	queue.watch('same', () => delivered.push('old'));
	queue.clear();
	queue.watch('same', (v) => delivered.push(v!));
	queue.watch('next', () => delivered.push('next'));
	expect(pending).toEqual(['same', 'same']);
	old.resolve('stale');
	await old.promise;
	expect(pending).toEqual(['same', 'same']);
	live.resolve('current');
	await live.promise;
	await Promise.resolve();
	expect(delivered).toEqual(['current', 'next']);
});

test('two views using one preview handler have independent lifetimes', async () => {
	const loaded = Promise.withResolvers<string>();
	const queue = new PreviewQueue<string>(() => loaded.promise);
	let hits = 0;
	const receive = () => hits++;
	const first = queue.watch('shared', receive);
	queue.watch('shared', receive);
	first();
	loaded.resolve('current');
	await loaded.promise;
	expect(hits).toBe(1);
});
