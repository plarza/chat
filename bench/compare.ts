// Two benchmark runs side by side: node bench/compare.ts <before> <after>

import { readFileSync } from 'node:fs';

const [a, b] = process.argv.slice(2);
if (!a || !b) throw new Error('usage: node bench/compare.ts <before label> <after label>');
const load = (l: string) => JSON.parse(readFileSync(new URL(`.data/${l}.json`, import.meta.url), 'utf8')) as Record<string, unknown>;
const flat = (r: Record<string, unknown>) => {
	const out: Record<string, number | string> = {};
	for (const [k, v] of Object.entries(r)) {
		if (k === 'label' || k === 'at') continue;
		if (v && typeof v === 'object') for (const [kk, vv] of Object.entries(v)) out[`${k}.${kk}`] = vv as number;
		else out[k] = v as number | string;
	}
	return out;
};
const A = flat(load(a));
const B = flat(load(b));
const fmt = (v: number | string | undefined) => (v === undefined ? '–' : typeof v === 'string' ? v : Number.isNaN(v) || v === null ? 'never' : Math.abs(v) >= 100 ? Math.round(v).toLocaleString('en') : String(Math.round(v * 10) / 10));
console.log(`| | ${a} | ${b} |\n|---|---:|---:|`);
for (const k of [...new Set([...Object.keys(A), ...Object.keys(B)])]) console.log(`| ${k} | ${fmt(A[k])} | ${fmt(B[k])} |`);
