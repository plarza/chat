// MP4 and QuickTime: read from their tables, and written as tables before pieces of what was read.
import { Bytes, reads } from '../bytes.ts';
import { aac, lasts, named, track, type Track } from './track.ts';

// ---- read

type Box = { is: string; at: number; to: number };
function* boxes(b: Bytes, from: number, to: number): Generator<Box> {
	for (let at = from; at + 8 <= to; ) {
		const long = b.u32(at) === 1, size = long ? b.un(at + 8, 8) : b.u32(at) || to - at;
		if (size < 8) return;
		yield { is: b.name(at + 4), at: at + (long ? 16 : 8), to: Math.min(at + size, to) };
		at += size;
	}
}
const within = (b: Bytes, box: Box | undefined, ...path: string[]): Box | undefined => { for (const is of path) { if (!box) return; const { at, to } = box; box = undefined; for (const x of boxes(b, at, to)) if (x.is === is) { box = x; break; } } return box; };
const VIDEO: Record<string, [is: string, settings: string]> = { avc1: ['avc', 'avcC'], avc3: ['avc', 'avcC'], hvc1: ['hevc', 'hvcC'], hev1: ['hevc', 'hvcC'], vp08: ['vp8', 'vpcC'], vp09: ['vp9', 'vpcC'], av01: ['av1', 'av1C'] };
const copied = (b: Bytes, at: number, to: number) => b.all.slice(at, to) as Uint8Array<ArrayBuffer>;

/** The settings inside an esds: descriptors in descriptors, 4 and in it 5. */
function described(b: Bytes, box: Box) {
	let kind = 0;
	for (let at = box.at + 4; at < box.to; ) {
		const tag = b.u8(at++);
		let size = 0;
		for (let i = 0; i < 4; i++) { const c = b.u8(at++); size = size * 128 + (c & 127); if (!(c & 128)) break; }
		if (tag === 3) { const f = b.u8(at + 2); at += 3 + (f & 128 ? 2 : 0) + (f & 64 ? 1 + b.u8(at + 3) : 0) + (f & 32 ? 2 : 0); }
		else if (tag === 4) kind = b.u8(at), at += 13;
		else if (tag === 5) return { kind, settings: copied(b, at, Math.min(at + size, box.to)) };
		else at += size;
	}
	return { kind };
}
/** How a track's bytes are to be understood, from the first entry of its stsd. The size of one frame of plain sound, where it is that. */
function entry(b: Bytes, t: Track, e: Box): number {
	if (t.kind === 'video') {
		const [is, settings] = VIDEO[e.is] ?? [];
		t.width = b.u16(e.at + 24), t.height = b.u16(e.at + 26), t.wide = t.width;
		if (!is) return 0;
		t.is = is, t.codec = is === 'vp8' ? 'vp8' : '';
		for (const x of boxes(b, e.at + 78, e.to)) {
			if (x.is === settings && is !== 'vp8') { t.codec = named(is, new Bytes(copied(b, x.at, x.to))); if (is !== 'vp9') t.settings = copied(b, x.at, x.to); }
			if (x.is === 'pasp') { const h = b.u32(x.at), v = b.u32(x.at + 4); if (h && v && h !== v) t.wide = Math.round((t.width * h) / v), t.keeps.push(box('pasp', copied(b, x.at, x.at + 8))); }
			if (x.is === 'colr') { const how = b.name(x.at); if (how === 'nclc') t.keeps.push(box('colr', word('nclx'), copied(b, x.at + 4, x.at + 10), [0])); else if (how === 'nclx') t.keeps.push(box('colr', copied(b, x.at, x.to))); }
		}
		return 0;
	}
	const version = b.u16(e.at + 8), bits = b.u16(e.at + 18);
	t.channels = b.u16(e.at + 16), t.rate = b.u32(e.at + 24) / 65536;
	let after = e.at + 28, each = (t.channels * bits) / 8, wide = bits, float = false, big = true, signed = true;
	if (version === 1) after += 16;
	if (version === 2) {
		after += b.u32(e.at + 28) > 72 ? b.u32(e.at + 28) - 36 : 36;
		t.rate = b.view.byteLength > e.at + 40 ? b.view.getFloat64(e.at + 32) : 0, t.channels = b.u32(e.at + 40), wide = b.u32(e.at + 48);
		const how = b.u32(e.at + 52);
		float = !!(how & 1), big = !!(how & 2), signed = !!(how & 4), each = b.u32(e.at + 56);
	}
	const inside = [...boxes(b, after, e.to)], wave = inside.find((x) => x.is === 'wave');
	if (wave) inside.push(...boxes(b, wave.at, wave.to));
	const has = (is: string) => inside.find((x) => x.is === is), little = has('enda') && b.u16(has('enda')!.at) === 1;
	const as = (is: string, size: number) => { t.is = is; return size * t.channels; };
	switch (e.is) {
		case 'mp4a': case '.mp3': {
			const d = has('esds') ? described(b, has('esds')!) : { kind: e.is === '.mp3' ? 0x6b : 0, settings: undefined };
			if (d.kind === 0x6b || d.kind === 0x69) t.is = t.codec = 'mp3';
			else if (d.settings) { const a = aac(d.settings); t.is = 'aac', t.codec = `mp4a.40.${a.kind}`, t.settings = d.settings, t.rate = a.rate || t.rate, t.channels = a.channels || t.channels; }
			return 0;
		}
		case 'Opus': {
			const o = has('dOps');
			if (!o) return 0;
			const s = copied(b, o.at, o.to), v = new DataView(s.buffer);                               // an OpusHead has the same, the other way round
			v.setUint16(2, v.getUint16(2), true), v.setUint32(4, v.getUint32(4), true), v.setInt16(8, v.getInt16(8), true), s[0] = 1;
			t.is = t.codec = 'opus', t.rate = 48000, t.settings = joined([word('OpusHead'), s]);
			return 0;
		}
		case 'fLaC': { const f = has('dfLa'); if (f) t.is = t.codec = 'flac', t.settings = joined([word('fLaC'), copied(b, f.at + 4, f.to)]); return 0; }
		case 'sowt': return as('s16le', 2);
		case 'twos': return as(bits === 8 ? 's8' : 's16be', bits / 8);
		case 'raw ': return as('u8', 1);
		case 'ulaw': case 'alaw': return as(e.is, 1);
		case 'in24': case 'in32': case 'fl32': case 'fl64': { const n = Number(e.is.slice(2)); return as(`${e.is[0] === 'f' ? 'f' : 's'}${n}${little ? 'le' : 'be'}`, n / 8); }
		case 'lpcm': return as(`${float ? 'f' : signed ? 's' : 'u'}${wide}${wide > 8 ? (big ? 'be' : 'le') : ''}`, each / Math.max(t.channels, 1));
		case 'ipcm': case 'fpcm': { const c = has('pcmC'), n = c ? b.u8(c.at + 5) : bits; return as(`${e.is[0] === 'f' ? 'f' : 's'}${n}${n === 8 ? '' : c && b.u8(c.at + 4) & 1 ? 'le' : 'be'}`, n / 8); }
	}
	return 0;
}

export interface Film { tracks: Track[]; /** Nothing would be better of a new wrapping: it is a plain MP4 that begins to play at once, with nothing in it but this. */ good: boolean }
export async function mp4(file: Blob): Promise<Film | undefined> {
	const read = reads(file), tops: { is: string; at: number; head: number; size: number; b?: Bytes }[] = [];
	for (let at = 0; at + 8 <= file.size; ) {
		const h = await read(at, 16), long = h.u32(0) === 1, size = long ? h.un(8, 8) : h.u32(0) || file.size - at;
		if (size < 8 || (!tops.length && !['ftyp', 'moov', 'mdat', 'wide', 'free', 'skip', 'pnot'].includes(h.name(4)))) break;
		const top: (typeof tops)[number] = { is: h.name(4), at, head: long ? 16 : 8, size };
		if (top.is === 'moof' && size < 1 << 24) top.b = await read(at + top.head, size - top.head);   // it was read with its head
		tops.push(top), at += size;
	}
	const top = tops.find((x) => x.is === 'moov');
	if (!top) return;
	const load = async (x: typeof top) => x.b ?? new Bytes(new Uint8Array(await file.slice(x.at + x.head, x.at + x.size).arrayBuffer()));
	const b = await load(top), all: Box = { is: 'moov', at: 0, to: b.length }, mvhd = within(b, all, 'mvhd');
	if (!mvhd) return;
	const second = b.u32(mvhd.at + (b.u8(mvhd.at) ? 20 : 12)) || 1, found: (Track & { id: number; on: boolean; frame: number })[] = [];
	let extra = [...boxes(b, 0, b.length)].some((x) => x.is === 'udta' || x.is === 'meta');
	for (const trak of boxes(b, 0, b.length)) {
		if (trak.is !== 'trak') continue;
		const mdia = within(b, trak, 'mdia'), hdlr = within(b, mdia, 'hdlr'), mdhd = within(b, mdia, 'mdhd'), stbl = within(b, mdia, 'minf', 'stbl'), stsd = within(b, stbl, 'stsd'), tkhd = within(b, trak, 'tkhd'), kind = hdlr && b.name(hdlr.at + 8);
		if (!mdhd || !stbl || !stsd || !tkhd || (kind !== 'vide' && kind !== 'soun')) { extra = true; continue; }
		if (within(b, trak, 'udta') || within(b, trak, 'meta')) extra = true;
		const t = track(kind === 'vide' ? 'video' : 'audio', file, b.u32(mdhd.at + (b.u8(mdhd.at) ? 20 : 12)) || 1), wide = b.u8(tkhd.at) ? 12 : 0, [first] = boxes(b, stsd.at + 8, stsd.to);
		const frame = first ? entry(b, t, first) : 0;
		t.turn = copied(b, tkhd.at + 40 + wide, tkhd.at + 76 + wide);
		if (!table(b, stbl, t, frame)) return;
		found.push(Object.assign(t, { id: b.u32(tkhd.at + 12 + wide * 2 / 3), on: !!(b.u8(tkhd.at + 3) & 1), frame }));
		const elst = within(b, trak, 'edts', 'elst');
		if (elst) {
			const big = b.u8(elst.at) === 1, each = big ? 20 : 12;
			for (let i = 0, wait = 0, n = Math.min(b.u32(elst.at + 4), 4096); i < n; i++) {
				const e = elst.at + 8 + i * each, length = (big ? b.un(e, 8) : b.u32(e)) / second, from = big ? b.i32(e + 8) * 2 ** 32 + b.u32(e + 12) : b.i32(e + 4);
				if (from < 0) wait += length;
				else t.shown.push({ wait, from, length: length * t.scale }), wait = 0;
			}
		}
	}
	let pieces = false;
	for (const top of tops) if (top.is === 'moof') pieces = true, fragment(await load(top), top.at, b, within(b, all, 'mvex'), found);
	for (const t of found) {
		const end = t.samples.end;
		t.shown = t.shown.map((s) => ({ ...s, length: Math.min(s.length || Infinity, end - s.from) })).filter((s) => s.length > 0);   // of a film in pieces its table says 0
		if (!t.shown.length && t.samples.count) t.shown = [{ wait: 0, from: 0, length: end }];
	}
	const order = tops.map((x) => x.is), brand = tops[0].is === 'ftyp' ? (await read(tops[0].at + 8, 4)).name(0) : 'qt  ', used = found.filter((t) => t.samples.count).sort((a, b) => Number(b.on) - Number(a.on));
	return { tracks: used, good: !extra && !pieces && brand !== 'qt  ' && order.indexOf('moov') < order.indexOf('mdat') && used.length === found.length };
}
/** The samples of a track, from its tables. Of plain sound a chunk is one: each of its frames would be otherwise. False: they contradict each other. */
function table(b: Bytes, stbl: Box, t: Track, frame: number) {
	const has = (is: string) => within(b, stbl, is), stts = has('stts'), ctts = has('ctts'), stss = has('stss'), stsz = has('stsz'), stz2 = has('stz2'), stsc = has('stsc'), stco = has('stco') ?? has('co64');
	if (!stts || !stsc || !stco || !(stsz ?? stz2)) return true;                                 // of a film in pieces: none here
	const wide = stco.is === 'co64' ? 8 : 4, chunks = Math.min(b.u32(stco.at + 4), (stco.to - stco.at - 8) / wide), z = (stsz ?? stz2)!, all = stsz ? b.u32(z.at + 4) : 0, bits = stz2 ? b.u8(z.at + 7) : 32, count = b.u32(z.at + 8);
	const size = (i: number) => (all && stsz ? all : stsz ? b.u32(z.at + 12 + i * 4) : bits === 4 ? (b.u8(z.at + 12 + (i >> 1)) >> (i & 1 ? 0 : 4)) & 15 : b.un(z.at + 12 + (i * bits) / 8, bits / 8));
	if (!frame && !all && count * (bits / 8) > z.to - z.at) return false;
	let time = 0, i = 0, step = 0, steps = 0, by = 0, late = 0, lates = 0, off = 0, next = 0, run = 0, per = 0;
	for (let c = 0; c < chunks && i < count; c++) {
		while (run < b.u32(stsc.at + 4) && b.u32(stsc.at + 8 + run * 12) <= c + 1) per = b.u32(stsc.at + 12 + run++ * 12);
		let at = b.un(stco.at + 8 + c * wide, wide);
		if (frame) {
			const n = Math.min(per, count - i), length = b.u32(stts.at + 12) || 1;
			if (at + n * frame <= t.store.size) t.samples.add(at, n * frame, time, time, n * length, true);
			time += n * length, i += n;
			continue;
		}
		for (let k = 0; k < per && i < count; k++, i++) {
			if (!steps) { if (step >= b.u32(stts.at + 4)) return false; steps = b.u32(stts.at + 8 + step * 8), by = b.u32(stts.at + 12 + step++ * 8); if (!steps) { k--, i--; continue; } }
			if (ctts && !lates && late < b.u32(ctts.at + 4)) lates = b.u32(ctts.at + 8 + late * 8), off = b.i32(ctts.at + 12 + late++ * 8);
			const n = size(i), key = !stss || (next < b.u32(stss.at + 4) && b.u32(stss.at + 8 + next * 4) === i + 1);
			if (key && stss) next++;
			if (at + n <= t.store.size) t.samples.add(at, n, time, time + (ctts ? off : 0), by, key);  // a file cut short is as long as it is
			at += n, time += by, steps--;
			if (lates) lates--;
		}
	}
	return true;
}
function fragment(m: Bytes, base: number, b: Bytes, mvex: Box | undefined, tracks: (Track & { id: number; frame: number })[]) {
	let after = base;
	for (const traf of boxes(m, 0, m.length)) {
		const tfhd = traf.is === 'traf' ? within(m, traf, 'tfhd') : undefined, t = tfhd && tracks.find((t) => t.id === m.u32(tfhd.at + 4));
		if (!tfhd || !t) continue;
		const flags = m.u32(tfhd.at) & 0xffffff, usual = mvex && [...boxes(b, mvex.at, mvex.to)].find((x) => x.is === 'trex' && b.u32(x.at + 4) === t.id), s = t.samples;
		let p = tfhd.at + 8;
		const take = (bit: number, n: number, or: number) => { if (!(flags & bit)) return or; p += n; return m.un(p - n, n); };
		const from = take(1, 8, flags & 0x20000 ? base : after);
		take(2, 4, 0);
		const lasts = take(8, 4, usual ? b.u32(usual.at + 12) : 0), size = take(16, 4, usual ? b.u32(usual.at + 16) : 0), how = take(32, 4, usual ? b.u32(usual.at + 20) : 0);
		const tfdt = within(m, traf, 'tfdt'), n = s.count;
		let time = tfdt ? m.un(tfdt.at + 4, m.u8(tfdt.at) ? 8 : 4) : n ? s.dts[n - 1] + s.lasts[n - 1] : 0, at = from;
		for (const x of boxes(m, traf.at, traf.to)) {
			if (x.is !== 'trun') continue;
			const f = m.u32(x.at) & 0xffffff;
			let q = x.at + 8;
			if (f & 1) at = from + m.i32(q), q += 4;
			const one = f & 4 ? m.u32((q += 4) - 4) : how, each = 4 * [0x100, 0x200, 0x400, 0x800].filter((k) => f & k).length;
			for (let i = 0, count = m.u32(x.at + 4); i < count && (each ? q + each <= x.to : i < 1 << 20); i++) {
				const d = f & 0x100 ? m.u32((q += 4) - 4) : lasts, n = f & 0x200 ? m.u32((q += 4) - 4) : size, h = f & 0x400 ? m.u32((q += 4) - 4) : i ? how : one, c = f & 0x800 ? m.i32((q += 4) - 4) : 0;
				if (at + n <= t.store.size) s.add(at, n, time, time + c, d, !(h & 0x10000));
				at += n, time += d;
			}
		}
		after = at;
	}
}

// ---- written

type Piece = Uint8Array | number[];
const joined = (all: Piece[]): Uint8Array<ArrayBuffer> => { const out = new Uint8Array(all.reduce((n, p) => n + p.length, 0)); let at = 0; for (const p of all) out.set(p, at), at += p.length; return out; };
const word = (s: string) => Array.from(s, (c) => c.charCodeAt(0));
const n16 = (n: number) => [(n >> 8) & 255, n & 255], n32 = (n: number) => [(n >>> 24) & 255, (n >>> 16) & 255, (n >>> 8) & 255, n & 255], n64 = (n: number) => [...n32(Math.floor(n / 2 ** 32)), ...n32(n % 2 ** 32)];
export const box = (is: string, ...all: Piece[]): Uint8Array<ArrayBuffer> => { const b = joined(all); return joined([n32(b.length + 8), word(is), b]); };
/** The same one after the other, as how many and what. */
function runs(n: number, of: (i: number) => number) {
	const out = new Uint32Array(n * 2);
	let k = 0;
	for (let i = 0; i < n; i++) { const v = of(i); if (k && out[k - 1] === v >>> 0) out[k - 2]++; else out[k++] = 1, out[k++] = v; }
	return table32(k / 2, out.subarray(0, k));
}
const table32 = (count: number, all: Uint32Array) => { const b = new Uint8Array(4 + all.length * 4), v = new DataView(b.buffer); v.setUint32(0, count); all.forEach((n, i) => v.setUint32(4 + i * 4, n)); return b; };
const NONE = [0, 0, 0, 0], SQUARE = [...n32(65536), ...NONE, ...NONE, ...NONE, ...n32(65536), ...NONE, ...NONE, ...NONE, ...n32(1 << 30)];

/** The film as an MP4 that begins to play at once: its tables, and then pieces of where its samples lie, side by side in the order they are played. AVC or AV1, and AAC. */
export function write(tracks: Track[]): Blob {
	interface Chunk { t: number; first: number; count: number; at: number; size: number; when: number }
	let chunks: Chunk[] = [];
	tracks.forEach((track, t) => {
		const s = track.samples, begins = s.dts[0] / track.scale - (track.shown[0] ? track.shown[0].from / track.scale - track.shown[0].wait : 0);
		for (let i = 0, c: Chunk | undefined; i < s.count; i++) {
			const when = begins + (s.dts[i] - s.dts[0]) / track.scale;
			if (!c || c.at + c.size !== s.at[i] || when - c.when > 0.5) chunks.push((c = { t, first: i, count: 0, at: s.at[i], size: 0, when }));
			c.count++, c.size += s.size[i];
		}
	});
	// As they lie, where that is about how they are played: then next to nothing has to be cut. Otherwise by when they are.
	let latest = -Infinity;
	const lies = chunks.toSorted((a, b) => a.at - b.at), fine = tracks.every((t) => t.store === tracks[0].store) && lies.every((c) => { latest = Math.max(latest, c.when); return latest - c.when < 1; });
	if (fine) chunks = lies;
	else chunks.sort((a, b) => a.when - b.when || a.t - b.t);
	const media = chunks.reduce((n, c) => n + c.size, 0), long = media > 2 ** 32 - 2 ** 26;
	const made = (from: number) => {
		const places = tracks.map(() => [] as number[]);
		let at = from;
		for (const c of chunks) places[c.t].push(at), at += c.size;
		return box('moov',
			box('mvhd', NONE, NONE, NONE, n32(1000), n32(Math.round(Math.max(...tracks.map(lasts)) * 1000)), n32(65536), n16(256), new Uint8Array(10), SQUARE, new Uint8Array(24), n32(tracks.length + 1)),
			...tracks.map((t, i) => {
				const s = t.samples, n = s.count, video = t.kind === 'video', own = chunks.filter((c) => c.t === i);
				let late = 0;
				for (let k = 0; k < n; k++) late = Math.max(late, s.dts[k] - s.pts[k]);
				const orders = s.pts.subarray(0, n).some((p, k) => p !== s.dts[k]), keys = s.key.subarray(0, n).every(Boolean), length = s.dts[n - 1] + s.lasts[n - 1] - s.dts[0], brief = Math.round(lasts(t) * 1000);
				const edits = t.shown.flatMap((x) => [...(x.wait ? [[x.wait * 1000, -1]] : []), [(x.length / t.scale) * 1000, x.from - s.dts[0] + late]]), trivial = edits.length === 1 && !edits[0][1] && Math.abs(edits[0][0] - (length / t.scale) * 1000) < 1;
				const sizes = new Uint32Array(n), places_ = places[i], per: number[] = [];
				sizes.set(s.size.subarray(0, n));
				own.forEach((c, k) => { if (!k || own[k - 1].count !== c.count) per.push(k + 1, c.count, 1); });
				const config = t.settings ?? new Uint8Array(), esds = (tag: number, ...all: Piece[]) => { const b = joined(all); return joined([[tag, 0x80, 0x80, 0x80 | (b.length >> 7), b.length & 127], b]); };
				const rate = Math.min(Math.round((s.bytes * 8 * t.scale) / Math.max(length, 1)), 2 ** 31);
				const entry = video
					? box(t.is === 'av1' ? 'av01' : 'avc1', new Uint8Array(6), n16(1), new Uint8Array(16), n16(t.width), n16(t.height), n32(72 << 16), n32(72 << 16), NONE, n16(1), new Uint8Array(32), n16(24), [255, 255], box(t.is === 'av1' ? 'av1C' : 'avcC', config), ...t.keeps)
					: box('mp4a', new Uint8Array(6), n16(1), new Uint8Array(8), n16(t.channels), n16(16), NONE, n32((t.rate < 65536 ? t.rate : 0) * 65536), box('esds', NONE, esds(3, n16(0), [0], esds(4, [0x40, 0x15, 0, 0, 0], n32(rate), n32(rate), esds(5, config)), esds(6, [2]))));
				return box('trak',
					box('tkhd', n32(3), NONE, NONE, n32(i + 1), NONE, n32(brief), new Uint8Array(12), n16(video ? 0 : 256), n16(0), video && t.turn?.length === 36 ? t.turn : SQUARE, n32(video ? t.wide * 65536 : 0), n32(video ? t.height * 65536 : 0)),
					...(trivial ? [] : [box('edts', box('elst', n32(1 << 24), n32(edits.length), ...edits.map(([d, m]) => [...n64(Math.round(d)), ...(m < 0 ? [255, 255, 255, 255, 255, 255, 255, 255] : n64(Math.round(m))), ...n32(65536)])))]),
					box('mdia', box('mdhd', n32(1 << 24), n64(0), n64(0), n32(t.scale), n64(length), n16(0x55c4), n16(0)), box('hdlr', NONE, NONE, word(video ? 'vide' : 'soun'), new Uint8Array(12), word(video ? 'Video\0' : 'Sound\0')),
						box('minf', video ? box('vmhd', n32(1), new Uint8Array(8)) : box('smhd', NONE, NONE), box('dinf', box('dref', NONE, n32(1), box('url ', n32(1)))),
							box('stbl', box('stsd', NONE, n32(1), entry), box('stts', NONE, runs(n, (k) => (k + 1 < n ? s.dts[k + 1] - s.dts[k] : s.lasts[k]))),
								...(orders ? [box('ctts', NONE, runs(n, (k) => s.pts[k] - s.dts[k] + late))] : []),
								...(keys ? [] : [box('stss', NONE, (() => { const at: number[] = []; for (let k = 0; k < n; k++) if (s.key[k]) at.push(k + 1); return table32(at.length, Uint32Array.from(at)); })())]),
								box('stsc', NONE, table32(per.length / 3, Uint32Array.from(per))), box('stsz', NONE, NONE, table32(n, sizes)),
								long ? box('co64', NONE, n32(places_.length), joined(places_.map(n64))) : box('stco', NONE, table32(places_.length, Uint32Array.from(places_)))))));
			}));
	};
	const ftyp = box('ftyp', word('isom'), n32(512), word('isomiso2avc1mp41')), mdat = long ? joined([n32(1), word('mdat'), n64(media + 16)]) : joined([n32(media + 8), word('mdat')]);
	const moov = made(ftyp.length + made(0).length + mdat.length), pieces: BlobPart[] = [ftyp, moov, mdat];
	// What lies side by side there, does here as one piece.
	for (let i = 0; i < chunks.length; ) {
		const { store } = tracks[chunks[i].t], from = chunks[i].at;
		let to = from;
		while (i < chunks.length && tracks[chunks[i].t].store === store && chunks[i].at === to) to += chunks[i++].size;
		pieces.push(store.slice(from, to));
	}
	return new Blob(pieces, { type: 'video/mp4' });
}
