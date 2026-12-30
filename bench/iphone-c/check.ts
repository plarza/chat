// check.ts RUN: the frames the numbers of a run were taken from, and those just before, side by side in RUN.check.png
import { writeFileSync } from 'node:fs';
import { run, COARSE, FINE, type Frame } from './lib.ts';
const r = run(`${import.meta.dir}/../.data/iphone-c/${process.argv[2]}`), files: string[] = [];
const picture = (f: Frame, name: string) => { const [w, h] = f.fine ? FINE : COARSE, p = `/tmp/check-${files.length}.pgm`; writeFileSync(p, Buffer.concat([Buffer.from(`P5 ${w} ${h} 255\n`), f.g])); files.push('(', p, '-resize', '201x437!', '-bordercolor', 'red', '-border', '1', ')'); console.log(name); };
const base = +(process.argv[3] ?? 0), step = +(process.argv[4] ?? 0.05), n = 14;
for (let i = 0; i < n; i++) { const t = base + i * step, f = r.frames.filter((f) => f.t <= t).at(-1); if (f) picture(f, `${t.toFixed(3)} frame ${f.t.toFixed(3)}`); }
Bun.spawnSync(['magick', ...files, '+append', `${import.meta.dir}/../.data/iphone-c/check.png`]);
