// floor.ts: what the runner and the simulator cost by themselves: from asking for a touch to the touch, and from the touch to the frame that shows it.
import { readFileSync } from 'node:fs';
import { run, median } from './lib.ts';
const r = run(`${import.meta.dir}/../.data/iphone-c/floor-floor-${process.argv[2] ?? 0}`);
const touches = readFileSync(`${import.meta.dir}/../.data/iphone-c/${r.name}.touches`, 'utf8').trim().split('\n').map((l) => l.split(' ').map(Number) as [number, number]);
const rows = r.events.filter((e) => e.what === 'touch').map((e) => {
	const t = touches.find(([made]) => made >= e.from - 0.01 && made <= e.to + 0.1);
	const f = t && r.frames.find((f) => f.changed && f.t > t[0]);
	return t && f ? { made: (t[0] - e.from) * 1e3, told: (t[1] - t[0]) * 1e3, seen: (f.t - t[0]) * 1e3, whole: (e.to - e.from) * 1e3 } : undefined;
}).filter((x) => x !== undefined);
for (const k of ['made', 'told', 'seen', 'whole'] as const) { const v = rows.map((x) => x[k]); console.log(k.padEnd(6), 'median', median(v).toFixed(1), 'from', Math.min(...v).toFixed(1), 'to', Math.max(...v).toFixed(1), 'ms, of', v.length); }
