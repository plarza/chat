// What probe.m and measure.ts wrote, read again.
import { existsSync, readFileSync } from 'node:fs';
export interface Frame { t: number; changed: boolean; fine: boolean; g: Uint8Array }
export interface Use { k: 'use'; t: number; mem: number; cpu: number; ins: number; wake: number; wr: number; rd: number; n: number; threads: number }
export interface Event { what: string; from: number; to: number; row?: number }
export interface Run { app: 'old' | 'new' | 'floor'; kind: string; load: [number, number]; when: string; events: Event[]; frames: Frame[]; uses: Use[]; procs: { t: number; pid: number }[]; begins: { t: number; pid: number }[]; name: string }
export const COARSE = [64, 140] as const, FINE = [201, 437] as const;
export function run(base: string): Run {
	const b = readFileSync(`${base}.bin`), v = new DataView(b.buffer, b.byteOffset, b.byteLength), frames: Frame[] = [];
	for (let p = 0; p + 16 <= b.length; ) {
		const fine = b[p + 9] === 1, size = fine ? FINE[0] * FINE[1] : COARSE[0] * COARSE[1];
		if (p + 16 + size > b.length) break;
		frames.push({ t: v.getFloat64(p, true), changed: b[p + 8] === 1, fine, g: b.subarray(p + 16, p + 16 + size) });
		p += 16 + size;
	}
	const lines = readFileSync(`${base}.jsonl`, 'utf8').split('\n').filter((l) => l.endsWith('}')).map((l) => JSON.parse(l));
	return { ...JSON.parse(readFileSync(`${base}.json`, 'utf8')), frames, uses: lines.filter((l) => l.k === 'use'), procs: lines.filter((l) => l.k === 'proc'), begins: existsSync(`${base}.begin`) ? readFileSync(`${base}.begin`, 'utf8').trim().split('\n').map((l) => ({ pid: +l.split(' ')[0]!, t: +l.split(' ')[1]! })) : [], name: base.split('/').at(-1)! };
}
export const median = (v: number[]) => { const s = [...v].sort((a, b) => a - b); return s.length ? (s[(s.length - 1) >> 1]! + s[s.length >> 1]!) / 2 : NaN; };
