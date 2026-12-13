// Compare identical message-height batches with the preceding layout implementation.
// git show a6c34a8:src/lib/client/viewport.ts > bench/.data/previous.ts
// bun bench/resize.ts
import { Viewport } from '../src/lib/client/viewport';
import type { Row } from '../src/lib/client/timeline-rows';
import type { TEvent } from '../src/lib/protocol';
import { writeFileSync } from 'node:fs';

const file = './.data/previous.ts';
const Previous = (await import(file)).Viewport;
function measure(size: number, incremental: boolean) {
	const rows: Row[] = Array.from({ length: size }, (_, i) => ({
		item: { kind: 'event', id: String(i), content: { type: 'text', body: 'Sample' } } as TEvent,
		grouped: false,
		tail: true
	}));
	const heights = new WeakMap<Row, number>(rows.map((r) => [r, 64]));
	const Layout = incremental ? Viewport : Previous;
	let view: Viewport = new Layout(rows, heights);
	let checksum = 0;
	const start = performance.now();
	for (let batch = 0; batch < 500; batch++) {
		const first = (batch * 83) % (size - 20);
		const anchor = view.anchor(first * 64);
		for (let i = 0; i < 12; i++) {
			const row = rows[first + i];
			const height = 48 + ((batch + i) % 40);
			heights.set(row, height);
			if (incremental) view.resize(row, height);
		}
		if (!incremental) view = new Layout(rows, heights);
		const { slots, below } = view.window(anchor, 800, []);
		checksum += slots.length + slots[0].gap + below;
	}
	return { ms: performance.now() - start, checksum };
}

const results = [];
for (const count of [200, 2000, 10000]) {
	const before: number[] = [],
		after: number[] = [];
	for (let run = 0; run < 6; run++) {
		const a = measure(count, run % 2 === 0);
		const b = measure(count, run % 2 !== 0);
		if (a.checksum !== b.checksum) throw Error('layout mismatch');
		if (run === 0) continue;
		before.push(run % 2 ? a.ms : b.ms);
		after.push(run % 2 ? b.ms : a.ms);
	}
	results.push({ count, before, after });
}
console.log(results);
writeFileSync(new URL('.data/resize.json', import.meta.url), JSON.stringify(results));
