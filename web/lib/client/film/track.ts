// What every kind of film comes down to: tracks, each a table of samples and where in a file their bytes lie. Reading one makes the table and nothing else; writing one
// (mp4.ts) puts a table before pieces of that same file, so a film that only needs another wrapping is never read.
import type { Bytes } from '../bytes.ts';

/** A part of a track that is shown: `length` ticks from tick `from` on, after `wait` seconds of nothing. */
export interface Shown { wait: number; from: number; length: number }
export interface Track {
	kind: 'video' | 'audio';
	/** 'avc', 'hevc', 'vp8', 'vp9', 'av1'; 'aac', 'mp3', 'opus', 'vorbis', 'flac', or how plain sound is written ('s16le', 'f32be', 'ulaw'…). */
	is: string;
	/** As WebCodecs has it, and its settings: an avcC for AVC, an AudioSpecificConfig for AAC. */
	codec: string;
	settings?: Uint8Array<ArrayBuffer>;
	/** Where the bytes are: the film's own file, or, where they lay in pieces there, one made of them. */
	store: Blob;
	/** Ticks in a second. */
	scale: number;
	samples: Samples;
	shown: Shown[];
	width: number;
	height: number;
	/** How wide it is shown where a dot isn't square; as wide as it is otherwise. */
	wide: number;
	/** The matrix of an MP4's track, as it is written there: how it is turned. */
	turn?: Uint8Array;
	/** Boxes about its picture that are kept: colr, pasp. */
	keeps: Uint8Array[];
	rate: number;
	channels: number;
}

/** Grows by itself; a film of hours has a million. */
export class Samples {
	count = 0;
	at = new Float64Array(1024);
	size = new Uint32Array(1024);
	/** In what order they are decoded, and when they are shown, in ticks. */
	dts = new Float64Array(1024);
	pts = new Float64Array(1024);
	lasts = new Float64Array(1024);
	key = new Uint8Array(1024);
	add(at: number, size: number, dts: number, pts: number, lasts: number, key: boolean) {
		const i = this.count++;
		if (i === this.at.length) for (const k of ['at', 'size', 'dts', 'pts', 'lasts', 'key'] as const) { const had = this[k], more = new (had.constructor as Float64ArrayConstructor)(i * 2); more.set(had); (this[k] as Float64Array) = more; }
		this.at[i] = at, this.size[i] = size, this.dts[i] = dts, this.pts[i] = pts, this.lasts[i] = lasts, this.key[i] = key ? 1 : 0;
	}
	/** Where only what is shown when is known: the order of decoding, spread over the same times, and how long each lasts. */
	timed(last: number) {
		const n = this.count, order = this.pts.slice(0, n).sort();
		let late = 0;
		for (let i = 0; i < n; i++) late = Math.max(late, order[i] - this.pts[i]);
		for (let i = 0; i < n; i++) this.dts[i] = order[i] - late;
		for (let i = 0; i + 1 < n; i++) this.lasts[i] = order[i + 1] - order[i];
		if (n) this.lasts[n - 1] = last > 0 ? last : n > 1 ? this.lasts[n - 2] : 1;
	}
	get first() { let m = Infinity; for (let i = 0; i < this.count; i++) m = Math.min(m, this.pts[i]); return m; }
	get end() { let m = 0; for (let i = 0; i < this.count; i++) m = Math.max(m, this.pts[i] + this.lasts[i]); return m; }
	get bytes() { let n = 0; for (let i = 0; i < this.count; i++) n += this.size[i]; return n; }
}
export const track = (kind: Track['kind'], store: Blob, scale: number): Track => ({ kind, store, scale, is: '', codec: '', samples: new Samples(), shown: [], width: 0, height: 0, wide: 0, keeps: [], rate: 0, channels: 0 });
/** All of it, from the moment the first of the film's tracks begins. */
export function whole(tracks: Track[]) {
	const begins = Math.min(...tracks.map((t) => t.samples.first / t.scale));
	for (const t of tracks) { const from = t.samples.first, wait = from / t.scale - begins; t.shown = [{ wait: wait > 1e-3 ? wait : 0, from, length: t.samples.end - from }]; }
}
/** How long it is shown, in seconds. */
export const lasts = (t: Track) => t.shown.reduce((n, s) => n + s.wait + s.length / t.scale, 0);

// ---- what codecs say of themselves

const hex = (n: number, digits = 2) => n.toString(16).padStart(digits, '0');
/** An avcC, hvcC, av1C or vpcC, as WebCodecs names it. */
export function named(is: string, b: Bytes): string {
	if (is === 'avc') return `avc1.${hex(b.u8(1))}${hex(b.u8(2))}${hex(b.u8(3))}`.toUpperCase().replace('AVC1', 'avc1');
	if (is === 'av1') return `av01.${b.u8(1) >> 5}.${String(b.u8(1) & 31).padStart(2, '0')}${b.u8(2) >> 7 ? 'H' : 'M'}.${b.u8(2) & 64 ? (b.u8(2) & 32 ? '12' : '10') : '08'}`;
	if (is === 'vp9') return `vp09.${[b.u8(4), b.u8(5) || 51, b.u8(6) >> 4 || 8].map((n) => String(n).padStart(2, '0')).join('.')}`;
	if (is !== 'hevc') return is;
	let fits = 0;
	for (let i = 0, f = b.u32(2); i < 32; i++) fits = (fits * 2 + ((f >>> i) & 1)) >>> 0;
	const limits = Array.from({ length: 6 }, (_, i) => b.u8(6 + i));
	while (limits.length && !limits.at(-1)) limits.pop();
	return ['hvc1', `${['', 'A', 'B', 'C'][b.u8(1) >> 6]}${b.u8(1) & 31}`, hex(fits, 1), `${b.u8(1) & 32 ? 'H' : 'L'}${b.u8(12)}`, ...limits.map((n) => hex(n, 1))].join('.').replace(/\.[^.]*$/, (s) => s.toUpperCase());
}

/** The bits of an H.264 unit, without the bytes that keep it from looking like a start code. */
class Bits {
	private at = 0;
	private readonly b: number[] = [];
	constructor(all: Uint8Array) { for (let i = 0; i < all.length; i++) if (!(i > 1 && all[i] === 3 && !all[i - 1] && !all[i - 2])) this.b.push(all[i]); }
	one = () => { const i = this.at++; return ((this.b[i >> 3] ?? 0) >> (7 - (i & 7))) & 1; };
	some = (n: number) => { let v = 0; while (n-- > 0) v = v * 2 + this.one(); return v; };
	/** Exp-Golomb. */
	ue = () => { let n = 0; while (n < 32 && !this.one()) n++; return 2 ** n - 1 + this.some(n); };
	se = () => { const v = this.ue(); return v & 1 ? (v + 1) / 2 : -v / 2; };
}
/** What an H.264 sequence says of its picture. */
export function sequence(sps: Uint8Array) {
	const b = new Bits(sps.subarray(1)), profile = b.some(8);
	b.some(16), b.ue();
	let chroma = 1, depth = 8;
	if ([100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135].includes(profile)) {
		chroma = b.ue();
		if (chroma === 3) b.one();
		depth = Math.max(8 + b.ue(), 8 + b.ue()), b.one();
		if (b.one()) for (let i = 0; i < (chroma === 3 ? 12 : 8); i++) if (b.one()) for (let k = 0, last = 8, next = 8; k < (i < 6 ? 16 : 64); k++) { if (next) next = (last + b.se() + 256) % 256; last = next || last; }
	}
	b.ue();
	const order = b.ue();
	if (order === 0) b.ue();
	else if (order === 1) { b.one(), b.se(), b.se(); for (let n = Math.min(b.ue(), 255); n-- > 0; ) b.se(); }
	b.ue(), b.one();
	const w = (b.ue() + 1) * 16, map = b.ue() + 1, frames = b.one();
	if (!frames) b.one();
	b.one();
	const [l, r, t, m] = b.one() ? [b.ue(), b.ue(), b.ue(), b.ue()] : [0, 0, 0, 0], x = chroma === 1 || chroma === 2 ? 2 : 1, y = (chroma === 1 ? 2 : 1) * (2 - frames);
	return { profile, plain: chroma === 1 && depth === 8, width: w - (l + r) * x, height: map * 16 * (2 - frames) - (t + m) * y };
}
/** An avcC of what stood among the pictures. */
export const avcC = (sps: Uint8Array, pps: Uint8Array) => {
	const high = sps[1] === 100 || sps[1] === 110 || sps[1] === 122 || sps[1] === 244;
	return new Uint8Array([1, sps[1], sps[2], sps[3], 0xff, 0xe1, sps.length >> 8, sps.length & 255, ...sps, 1, pps.length >> 8, pps.length & 255, ...pps, ...(high ? [0xfd, 0xf8, 0xf8, 0] : [])]);
};
/** Whether every screen shows this H.264: 8 bits, 4:2:0, frames as anybody decodes them. */
export function plain(settings?: Uint8Array) {
	if (!settings || settings.length < 9 || !(settings[5] & 31)) return false;
	const s = sequence(settings.subarray(8, 8 + ((settings[6] << 8) | settings[7])));
	return [66, 77, 88, 100].includes(s.profile) && s.plain;
}

export const RATES = [96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350];
/** What an AudioSpecificConfig says; `kind` 2 is AAC-LC. */
export function aac(b: Uint8Array) {
	const bits = new Bits(b.map((x) => x)), type = () => { const t = bits.some(5); return t === 31 ? 32 + bits.some(6) : t; }, rate = () => { const i = bits.some(4); return i === 15 ? bits.some(24) : (RATES[i] ?? 0); };
	const kind = type(), hz = rate(), channels = [0, 1, 2, 3, 4, 5, 6, 8][bits.some(4)] ?? 0;
	return { kind, rate: kind === 5 || kind === 29 ? rate() : hz, channels: kind === 29 ? 2 : channels };
}
/** An AudioSpecificConfig of AAC-LC. */
export const lc = (rate: number, channels: number) => { const i = RATES.indexOf(rate), c = channels === 8 ? 7 : channels; return new Uint8Array([(2 << 3) | (i >> 1), ((i & 1) << 7) | (c << 3)]); };
