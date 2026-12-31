// Matroska and WebM, read from front to end: one element after the other, going into what holds others. So a recording that was never finished, whose sizes and length
// nobody wrote, is read like any other.
import { Bytes, bytes, MOST } from '../bytes.ts';
import { aac, named, track, whole, type Track } from './track.ts';

const HOLDS = new Set([0x18538067, 0x1f43b675, 0xa0]), WINDOW = 1 << 22;        // a segment, a cluster, a block and what goes with it
/** An element: what it is and how long, and where it begins. An unknown length is -1. */
function element(b: Bytes, at: number) {
	const first = b.u8(at), n = Math.clz32(first) - 23;
	if (n > 4) return;
	const is = b.un(at, n === 3 ? 0 : n) || (b.u8(at) << 16) | (b.u8(at + 1) << 8) | b.u8(at + 2), a = b.u8(at + n), m = Math.clz32(a) - 23;
	if (m > 8) return;
	let size = a & (0xff >> m), open = size === 0xff >> m;
	for (let i = 1; i < m; i++) { const x = b.u8(at + n + i); size = size * 256 + x, open &&= x === 255; }
	return { is, at: at + n + m, size: open ? -1 : size };
}
function* elements(b: Bytes, from: number, to: number) {
	for (let at = from; at < to; ) { const e = element(b, at); if (!e || e.size < 0) return; yield { ...e, to: Math.min(e.at + e.size, to) }; at = e.at + e.size; }
}
const whole_ = (b: Bytes, at: number, size: number) => { let n = 0; for (let i = 0; i < Math.min(size, 8); i++) n = n * 256 + b.u8(at + i); return n; };
const real = (b: Bytes, at: number, size: number) => (size === 4 && b.in(at, 4) ? b.view.getFloat32(at) : size === 8 && b.in(at, 8) ? b.view.getFloat64(at) : 0);

const CODECS: Record<string, string> = { 'V_MPEG4/ISO/AVC': 'avc', 'V_MPEGH/ISO/HEVC': 'hevc', V_VP8: 'vp8', V_VP9: 'vp9', V_AV1: 'av1', A_AAC: 'aac', 'A_MPEG/L3': 'mp3', A_OPUS: 'opus', A_VORBIS: 'vorbis', A_FLAC: 'flac' };
interface Entry extends Track { number: number; usual: number; /** The start of each frame, that all have and nobody wrote. */ before?: Uint8Array<ArrayBuffer>; last: number; /** Seconds of nothing its encoder put before the sound. */ late: number }
function entries(b: Bytes, file: Blob, scale: number): Entry[] {
	const all: Entry[] = [];
	for (const e of elements(b, 0, b.length)) {
		if (e.is !== 0xae) continue;
		const t: Entry = Object.assign(track('video', file, Math.round(1e9 / scale)), { number: 0, usual: 0, last: 0, late: 0 });
		let codec = '', kind = 0, bits = 16, dw = 0, dh = 0, off = false;
		for (const x of elements(b, e.at, e.to)) {
			if (x.is === 0xd7) t.number = whole_(b, x.at, x.size);
			else if (x.is === 0x83) kind = whole_(b, x.at, x.size);
			else if (x.is === 0x86) codec = b.name(x.at, x.size).replace(/\0+$/, '');
			else if (x.is === 0x63a2) t.settings = b.all.slice(x.at, x.to) as Uint8Array<ArrayBuffer>;
			else if (x.is === 0x23e383) t.usual = whole_(b, x.at, x.size) / scale;
			else if (x.is === 0x56aa) t.late = whole_(b, x.at, x.size) / 1e9;
			else if (x.is === 0xe0) for (const v of elements(b, x.at, x.to)) {
				const n = whole_(b, v.at, v.size);
				if (v.is === 0xb0) t.width = n;
				if (v.is === 0xba) t.height = n;
				if (v.is === 0x54b0) dw = n;
				if (v.is === 0x54ba) dh = n;
			} else if (x.is === 0xe1) for (const v of elements(b, x.at, x.to)) {
				if (v.is === 0xb5) t.rate = real(b, v.at, v.size);
				if (v.is === 0x9f) t.channels = whole_(b, v.at, v.size);
				if (v.is === 0x6264) bits = whole_(b, v.at, v.size);
			} else if (x.is === 0x6d80) for (const c of elements(b, x.at, x.to)) for (const d of elements(b, c.at, c.to)) {
				if (d.is === 0x5035) off = true;                           // encrypted
				if (d.is === 0x5034) { let how = 0; for (const s of elements(b, d.at, d.to)) { if (s.is === 0x4254) how = whole_(b, s.at, s.size); if (s.is === 0x4255) t.before = b.all.slice(s.at, s.to) as Uint8Array<ArrayBuffer>; } if (how !== 3) off = true; }
			}
		}
		if (kind !== 1 && kind !== 2) continue;
		t.kind = kind === 1 ? 'video' : 'audio', t.wide = dw && dh ? Math.round((t.height * dw) / dh) : t.width;
		if (t.kind === 'video' && t.wide !== t.width && Math.abs(t.wide - t.width) < 2) t.wide = t.width;
		t.is = off ? '' : codec === 'A_PCM/INT/LIT' ? (bits === 8 ? 'u8' : `s${bits}le`) : codec === 'A_PCM/INT/BIG' ? `s${bits}be` : codec === 'A_PCM/FLOAT/IEEE' ? `f${bits}le` : (CODECS[codec] ?? (codec.startsWith('A_AAC') ? 'aac' : ''));
		if (t.is === 'aac') { const a = aac(t.settings ?? new Uint8Array()); t.codec = `mp4a.40.${a.kind}`, t.rate = a.rate || t.rate, t.channels = a.channels || t.channels; if (!t.settings) t.is = ''; }
		else if (t.is === 'vp9') t.settings = undefined, t.codec = 'vp09.00.51.08';                // what is in it says the rest
		else t.codec = t.settings && t.kind === 'video' ? named(t.is, new Bytes(t.settings)) : t.is === 'av1' ? 'av01.0.08M.08' : t.is;
		if (!t.rate && t.kind === 'audio') t.rate = 48000;
		all.push(t);
	}
	return all;
}

export async function mkv(file: Blob, told?: (part: number) => void): Promise<Track[] | undefined> {
	const store: BlobPart[] = [];
	let parts: Uint8Array<ArrayBuffer>[] = [], put = 0;                      // what is in the blocks, side by side: between them stand their heads
	let from = 0, b = await bytes(file, 0, WINDOW), scale = 1e6, tracks: Entry[] = [], cluster = 0, group: { t: Entry; i: number } | undefined;
	if (b.u32(0) !== 0x1a45dfa3) return;
	for (let at = 0; at < file.size; ) {
		const window = async (n: number) => { store.push(new Blob(parts)), parts = [], b = await bytes(file, (from = at), Math.max(WINDOW, n)), told?.(at / file.size); };
		if (at - from + 64 > b.length && from + b.length < file.size) await window(0);
		let e = element(b, at - from);
		if (!e) break;
		if ((e.is === 0xa3 || e.is === 0xa1) && e.at + e.size > b.length && from + e.at + e.size <= file.size) await window(e.size + 64), e = element(b, 0)!;
		const start = from + e.at;
		if (HOLDS.has(e.is)) { if (e.is === 0xa0) group = undefined; at = start; continue; }
		if (e.size < 0) break;
		if (e.is === 0xe7) cluster = whole_(b, e.at, e.size);
		else if (e.is === 0x9b && group) { const s = group.t.samples, each = whole_(b, e.at, e.size) / Math.max(s.count - group.i, 1); for (let i = group.i; i < s.count; i++) s.lasts[i] = each; group.t.last = each; }
		else if (e.is === 0xfb && group) for (let i = group.i; i < group.t.samples.count; i++) group.t.samples.key[i] = 0;
		else if (e.is === 0x1549a966 || (e.is === 0x1654ae6b && !tracks.length)) {
			const all = await bytes(file, start, Math.min(e.size, MOST * 16));
			if (e.is === 0x1654ae6b) tracks = entries(all, file, scale);
			else for (const x of elements(all, 0, all.length)) if (x.is === 0x2ad7b1) scale = whole_(all, x.at, x.size) || 1e6;
		} else if (e.is === 0xa3 || e.is === 0xa1) {
			const number = b.u8(e.at) & 128 ? b.u8(e.at) & 127 : ((b.u8(e.at) & 63) << 8) | b.u8(e.at + 1), t = tracks.find((t) => t.number === number);
			let p = e.at + (b.u8(e.at) & 128 ? 1 : 2);
			const time = cluster + ((b.u16(p) << 16) >> 16), flags = b.u8(p + 2), lace = (flags >> 1) & 3, end = e.at + e.size;
			p += 3;
			if (t && end <= b.length) {
				const s = t.samples, i = s.count, key = e.is === 0xa1 || !!(flags & 128), take = (at: number, size: number, time: number, key: boolean) => { if (size <= 0) return; const own = b.part(at, size) as Uint8Array<ArrayBuffer>, n = own.length + (t.before?.length ?? 0); if (t.before) parts.push(t.before); parts.push(own), s.add(put, n, 0, time, 0, key), put += n; };
				if (!lace) take(p, end - p, time, key);
				else {                                                     // several, one after the other: their sizes first
					const n = b.u8(p++) + 1, sizes: number[] = [];
					if (lace === 2) for (let k = 0; k < n - 1; k++) sizes.push((end - p) / n);
					else if (lace === 1) for (let k = 0; k < n - 1; k++) { let size = 0, x; do size += x = b.u8(p++); while (x === 255); sizes.push(size); }
					else for (let k = 0, size = 0; k < n - 1; k++) { const m = Math.clz32(b.u8(p)) - 23; let v = b.u8(p) & (0xff >> m); for (let j = 1; j < m && j < 8; j++) v = v * 256 + b.u8(p + j); p += Math.min(m, 8); size = k ? size + v - (2 ** (7 * m - 1) - 1) : v; sizes.push(size); }
					let q = p;
					for (let k = 0; k < n; k++) { const size = Math.floor(k < n - 1 ? sizes[k] : end - q); if (size < 0 || q + size > end) break; take(q, size, time + k * (t.usual || 0), true), q += size; }
				}
				if (e.is === 0xa1) group = { t, i };
			}
		}
		at = start + e.size;
	}
	const all = tracks.filter((t) => t.samples.count), held = new Blob([...store, ...parts]);
	for (const t of all) {
		const s = t.samples;
		t.store = held;
		if (s.count > 1 && t.usual && s.pts[1] === s.pts[0]) t.usual = 0;
		s.timed(t.last || t.usual);
		// Thousandths of a second are too coarse for sound, and frames an even time apart are made so again.
		const each = t.is === 'aac' ? (1024 / t.rate) * (t.settings && aac(t.settings).kind !== 2 ? 2 : 1) : t.usual / t.scale;
		if (each) even(t, each);
	}
	if (all.length) whole(all);
	for (const t of all) if (t.is === 'aac') for (const s of t.shown) { const n = Math.min(Math.round(t.late * t.scale), s.length - 1); s.from += n, s.length -= n; }   // Opus loses its own as it is decoded
	return all;
}
/** Times that were rounded, on the grid they came from, as long as they are close to it. */
function even(t: Track, each: number) {
	const s = t.samples, fine = t.kind === 'audio' ? t.rate : 90000, off = 2 / t.scale, first = s.pts.slice(0, s.count).sort()[0] / t.scale;
	const at = (ticks: number) => { const n = Math.round((ticks / t.scale - first) / each); return Math.abs(ticks / t.scale - first - n * each) < off ? n * each + first : ticks / t.scale; };
	for (let i = 0; i < s.count; i++) s.pts[i] = Math.round(at(s.pts[i]) * fine);
	s.timed(Math.round(each * fine)), t.scale = fine;
}
