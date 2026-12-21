import { expect, test } from 'bun:test';
import { page, serve } from './support';

const app = serve();

test('fast scrolling skips vanished avatars and bounds simultaneous presence requests', async () => {
	await page.goto(app);
	await page.waitForSelector('text=paradoxes');
	const result = await page.evaluate(async () => {
		const { api } = await import('/src/lib/client/api.ts' as string);
		const { people } = await import('/src/lib/client/people.svelte.ts' as string);
		const get = api.get;
		const open = Promise.withResolvers<void>();
		const ready = Promise.withResolvers<void>();
		const done = Promise.withResolvers<void>();
		const requests: string[] = [];
		let active = 0;
		let peak = 0;
		let completed = 0;
		api.get = async (path: string) => {
			if (!path.includes('scrolltest')) return get(path);
			requests.push(path);
			peak = Math.max(peak, ++active);
			if (active === 4) ready.resolve();
			await open.promise;
			active--;
			if (++completed === 16) done.resolve();
			return { presence: 'online' };
		};
		const cleanup = [];
		try {
			for (let i = 0; i < 64; i++) {
				const stop = people.watchPresence('@scrolltest' + i + ':demo');
				if (i < 48) stop();
				else cleanup.push(stop);
			}
			const stop = people.watchPresence('@scrolltest60:demo');
			stop();
			stop();
			await ready.promise;
			open.resolve();
			await done.promise;
			return { count: requests.length, peak, distinct: new Set(requests).size };
		} finally {
			api.get = get;
			for (const end of cleanup) end();
		}
	});
	expect(result).toEqual({ count: 16, peak: 4, distinct: 16 });
}, 16_384);
