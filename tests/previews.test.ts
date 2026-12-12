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
