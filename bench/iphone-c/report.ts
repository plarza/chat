#!/usr/bin/env bun
// report.ts [-v]: the table of ../iphone-c.md out of bench/.data/iphone-c, medians with their least and most, and the load they were measured at. -v: every single one.
import { readdirSync } from 'node:fs';
import { run, median, COARSE, FINE, type Run, type Frame } from './lib.ts';

const verbose = process.argv.includes('-v'), data = `${import.meta.dir}/../.data/iphone-c`;
const runs = readdirSync(data).filter((f) => /^(start|tour|rest-list|rest-chat)-(old|new|floor)-\d+\.json$/.test(f)).map((f) => f.slice(0, -5)).sort().map((f) => run(`${data}/${f}`)).filter((r) => Math.max(...r.load) <= 64);
/** From asking for a touch until it is made, as floor.ts measured it. */
const TOUCH = 0.0165;

// ---- what is on the screen
type Box = [number, number, number, number];                  // points: left, top, right, bottom
const cells = (b: Box, [w, h]: readonly [number, number]): number[] => {
	const out: number[] = [];
	for (let y = Math.ceil((b[1] / 874) * h); y < Math.floor((b[3] / 874) * h); y++) for (let x = Math.ceil((b[0] / 402) * w); x < Math.floor((b[2] / 402) * w); x++) out.push(y * w + x);
	return out;
};
const middle = (g: Uint8Array, at: number[]) => { const n = new Uint32Array(256); for (const i of at) n[g[i]!]!++; let s = 0; for (let v = 0; v < 256; v++) if ((s += n[v]!) * 2 >= at.length) return v; return 0; };
/** The first frame from which on nine tenths of what is written or drawn in the box at the end is there, in its place. */
function there(frames: Frame[], box: Box): Frame | undefined {
	const last = frames.at(-1);
	if (!last) return undefined;
	const at = cells(box, last.fine ? FINE : COARSE), ground = middle(last.g, at), ink = at.filter((i) => Math.abs(last.g[i]! - ground) > (last.fine ? 12 : 4));
	let first: Frame | undefined;
	for (const f of [...frames].reverse()) {
		if (f.fine !== last.fine) break;
		let same = 0;
		for (const i of ink) if (Math.abs(f.g[i]! - last.g[i]!) <= (last.fine ? 24 : 6)) same++;
		if (same < ink.length * 0.9) break;
		first = f;
	}
	return first;
}
/** The first frame that shows them at all, wherever the page they are on has got to: the C app's comes in from the right, the Swift app's from the right and below. An
 *  eighth of the screen or more is, moved by as much, the end's picture: a correlation above 0.6, where the list before it has 0.4 at most. */
function sliding(frames: Frame[], box: Box): Frame | undefined {
	const last = frames.at(-1);
	if (!last?.fine) return undefined;
	const [w, h] = FINE, end = last.g, top = Math.ceil((box[1] / 874) * h) + 16, bottom = Math.floor((box[3] / 874) * h);
	for (const f of frames) {
		if (!f.fine) continue;
		const now = f.g;
		for (let dy = 0; dy > -16; dy -= 2) for (let by = 0; by < (w * 7) / 8; by += 2) {
			let n = 0, a = 0, b = 0, aa = 0, bb = 0, ab = 0;
			for (let y = top; y < bottom; y += 3) for (let x = by + 1; x < w - 1; x += 2) { const u = now[y * w + x]!, v = end[(y + dy) * w + x - by]!; n++, a += u, b += v, aa += u * u, bb += v * v, ab += u * v; }
			const va = aa - (a * a) / n, vb = bb - (b * b) / n;
			if (va > n && vb > n && (ab - (a * b) / n) / Math.sqrt(va * vb) > 0.6) return f;
		}
	}
	return undefined;
}
const NAMES: Box = [76, 140, 330, 700], LIST: Box = [0, 140, 402, 700], TALK: Box = [0, 130, 402, 730];

// ---- the numbers
type Numbers = Record<string, { old: number[]; new: number[]; floor: number[]; unit: string; load: number[] }>;
const all: Numbers = {};
const put = (what: string, r: Run, v: number | undefined, unit: string) => {
	const at = (all[what] ??= { old: [], new: [], floor: [], unit, load: [] });
	if (v === undefined || !Number.isFinite(v)) { console.error(`${r.name}: nothing for "${what}"`); return; }
	at[r.app].push(v), at.load.push(...r.load);
	if (verbose) console.log(r.name.padEnd(16), what.padEnd(52), v.toFixed(1), unit);
};
const use = (r: Run, t: number) => r.uses.filter((u) => u.t <= t && u.n).at(-1);
const MB = 1 / 1048576;
for (const r of runs) {
	if (r.kind === 'start') r.events.forEach((e, i) => {
		const p = r.procs.find((p) => p.t >= e.from), began = p && r.begins.find((b) => b.pid === p.pid)?.t;
		if (!p || !began) return console.error(`${r.name}: no process`);
		const end = Math.min(p.t + 8.5, r.events[i + 1]?.from ?? Infinity), f = r.frames.filter((f) => f.t >= p.t && f.t <= end), kind = e.what === 'cold' ? 'first start after an install' : 'start';
		const names = there(f, NAMES)!.t, whole = there(f, LIST)!.t, a = use(r, began), b = use(r, whole);
		put(`${kind}: the simulator's loader, before the program begins`, r, (began - p.t) * 1e3, 'ms');
		put(`${kind}: from its beginning until the chats' names and words are there`, r, (names - began) * 1e3, 'ms');
		put(`${kind}: until their faces are too`, r, (whole - began) * 1e3, 'ms');
		put(`${kind}: processor time from its beginning until then, and 2 s on`, r, a && use(r, whole + 2) && (use(r, whole + 2)!.cpu - a.cpu) * 1e3, 'ms');
	});
	if (r.kind === 'tour') {
		for (const e of r.events) if (e.what.startsWith('open') && e.what !== 'open long') {
			const f = r.frames.filter((f) => f.t >= e.from && f.t <= e.from + 1.25 && f.fine), again = e.what === 'open again' ? 'a chat, again' : 'a chat, the first time', touched = e.from + TOUCH + 0.06;
			put(`${again}: from letting go to its messages`, r, (sliding(f, TALK)?.t ?? NaN) * 1e3 - touched * 1e3, 'ms');
			put(`${again}: until they stand still`, r, (there(f, TALK)?.t ?? NaN) * 1e3 - touched * 1e3, 'ms');
		}
		const at = (what: string) => r.events.find((e) => e.what === what)!;
		put('memory after the start', r, use(r, at('after start').to)!.mem * MB, 'MB');
		put('memory in the long chat', r, use(r, at('in the long chat').to)!.mem * MB, 'MB');
		put('memory after twelve chats', r, use(r, at('tour').to)!.mem * MB, 'MB');
		put('memory in the background', r, use(r, at('in the background').to)!.mem * MB, 'MB');
		put('threads in the list', r, use(r, at('after start').to)!.threads, '');
		const a = use(r, at('tour').from)!, b = use(r, at('tour').to)!;
		put('processor time for twelve chats', r, (b.cpu - a.cpu) * 1e3, 'ms');
		put('written to disk for twelve chats', r, (b.wr - a.wr) * MB, 'MB');
		let late = 0, most = 0, moving = 0, shown = 0;
		for (const e of r.events.filter((e) => e.what === 'throw')) {
			const t = r.frames.filter((f) => f.changed && f.t >= e.from + TOUCH && f.t <= e.from + 1.4).map((f) => f.t).filter((t, i, v) => !i || t - v[i - 1]! > 0.004);
			for (let i = 1; i < t.length; i++) { const gap = t[i]! - t[i - 1]!; if (gap > 0.12) continue; moving += gap, shown++, most = Math.max(most, gap); if (gap > 0.025) late++; }
		}
		put('thrown long chat: frames a second', r, shown / moving, '');
		put('thrown long chat: frames late by more than one, a second', r, late / moving, '');
		put('thrown long chat: the longest wait for a frame', r, most * 1e3, 'ms');
	}
	if (r.kind.startsWith('rest')) {
		const e = r.events[0]!, a = use(r, e.from)!, b = use(r, e.to)!, s = b.t - a.t, where = r.kind === 'rest-list' ? 'in the list' : 'in a chat';
		put(`at rest ${where}, 60 s: processor time`, r, ((b.cpu - a.cpu) * 1e3 * 60) / s, 'ms');
		put(`at rest ${where}, 60 s: wake-ups a second`, r, (b.wake - a.wake) / s, '');
		put(`at rest ${where}, 60 s: frames shown`, r, r.frames.filter((f) => f.changed && f.t > e.from && f.t < e.to).length, '');
	}
}
const n = (v: number) => (!Number.isFinite(v) ? '–' : Math.abs(v) >= 100 ? v.toFixed(0) : v.toFixed(1)), say = (v: number[], u: string) => `${n(median(v))}${u && ' '}${u} (${n(Math.min(...v))}–${n(Math.max(...v))}, ${v.length})`;
console.log('| Simulator | Swift | C | | Load |\n|---|--:|--:|--:|--:|');
for (const [what, v] of Object.entries(all)) {
	const a = median(v.old), b = median(v.new), k = b / a;
	console.log(`| ${what} | ${say(v.old, v.unit)} | ${say(v.new, v.unit)} | ${Number.isFinite(k) && a > 0 ? (k <= 1 ? `${(1 / k).toFixed(1)}× less` : `**${k.toFixed(1)}× more**`) : ''} | ${Math.min(...v.load).toFixed(0)}–${Math.max(...v.load).toFixed(0)} |`);
}
