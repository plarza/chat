// The pictures and the sound of a film anew, as H.264 and AAC: Chrome decodes and encodes, on the machine's own video chip where it has one. What is shown when stays as it was.
import { Bytes } from '../bytes.ts';
import { named, RATES, Samples, type Track } from './track.ts';

/** Where a moment of a track lies in the film, in seconds; before 0 where it isn't shown. */
function placed(t: Track) {
	let at = 0;
	const all = t.shown.map((s) => { const p = { at: (at += s.wait), from: s.from, to: s.from + s.length }; at += s.length / t.scale; return p; });
	return { all, seconds: at, of: (tick: number, end: number) => { for (const p of all) if (tick < p.to && end > p.from) return p.at + Math.max(tick - p.from, 0) / t.scale; return -1; } };
}
/** Whether its parts follow one another as they lie there: what is shown twice or backwards can't be made in one go. */
export const straight = (t: Track) => t.shown.every((s, i) => !i || s.from >= t.shown[i - 1].from + t.shown[i - 1].length - 1);

/** A film's samples one after the other, a few MB of it at a time. */
function feed(t: Track) {
	const s = t.samples, WINDOW = 1 << 22;
	let from = 0, has = new Uint8Array();
	return async (i: number) => {
		const at = s.at[i], n = s.size[i];
		if (at < from || at + n > from + has.length) has = new Uint8Array(await t.store.slice((from = at), at + Math.max(n, WINDOW)).arrayBuffer());
		return has.subarray(at - from, at - from + n);
	};
}
const next = (c: EventTarget) => new Promise<void>((yes) => c.addEventListener('dequeue', () => yes(), { once: true }));
/** Encoded pieces, as a track's samples. */
class Made {
	private parts: BlobPart[] = [];
	private at = 0;
	samples = new Samples();
	add(c: EncodedVideoChunk | EncodedAudioChunk, time: number, lasts: number) { const b = new Uint8Array(c.byteLength); c.copyTo(b); this.parts.push(b), this.samples.add(this.at, b.length, time, time, lasts, c.type === 'key'), this.at += b.length; if (this.parts.length > 256) this.parts = [new Blob(this.parts)]; }
	get store() { return new Blob(this.parts); }
}

const LEVELS = [[1620, 40500, 30], [3600, 108000, 31], [8192, 245760, 40], [8704, 522240, 42], [22080, 589824, 50], [36864, 983040, 51], [36864, 2073600, 52]];
async function able(w: number, h: number, rate: number, bitrate: number): Promise<VideoEncoderConfig | undefined> {
	const blocks = Math.ceil(w / 16) * Math.ceil(h / 16), level = LEVELS.find(([size, speed]) => blocks <= size && blocks * rate <= speed)?.[2] ?? 52;
	for (const hardwareAcceleration of ['prefer-hardware', 'no-preference'] as const) for (const profile of ['6400', '4D00', '42E0']) {
		const c: VideoEncoderConfig = { codec: `avc1.${profile}${level.toString(16)}`, width: w, height: h, bitrate, framerate: rate, hardwareAcceleration, latencyMode: 'quality', avc: { format: 'avc' } };
		if ((await VideoEncoder.isConfigSupported(c)).supported) return c;
	}
}
export async function pictures(t: Track, bitrate: number | undefined, told: (part: number) => void, gone: AbortSignal): Promise<Track | undefined> {
	const s = t.samples, place = placed(t), k = Math.min(1, 1080 / Math.min(t.wide, t.height), 1920 / Math.max(t.wide, t.height)), even = (n: number) => Math.max(2, Math.round((n * k) / 2) * 2), w = even(t.wide), h = even(t.height);
	const rate = Math.min(Math.max(s.count / Math.max((s.end - s.first) / t.scale, 1e-3), 1), 240), own = (s.bytes * 8) / Math.max((s.end - s.first) / t.scale, 1e-3);
	// As much as a good H.264 of this size takes, and never more than it had, with what H.264 needs over newer kinds.
	bitrate ??= Math.max(Math.min(3.4e6 * ((w * h) / (1920 * 1080)) ** 0.95 * Math.max(rate / 30, 1) ** 0.5, own * (t.is === 'avc' || t.is === 'vp8' ? 1.1 : 1.8)), 2e5);
	const how = await able(w, h, rate, Math.round(bitrate)), from: VideoDecoderConfig = { codec: t.codec, codedWidth: t.width, codedHeight: t.height, description: t.settings };
	if (!how || !(await VideoDecoder.isConfigSupported(from).catch(() => ({ supported: false }))).supported) return;
	const made = new Made(), waits: VideoFrame[] = [], times = new Map<number, [at: number, lasts: number]>(), SCALE = 90000, KEY = 2;
	let settings: Uint8Array<ArrayBuffer> | undefined, trouble: unknown, key = -Infinity, canvas: OffscreenCanvas | undefined, first = true, colors: VideoColorSpaceInit | undefined;
	const fails = (e: unknown) => void (trouble ??= e);
	const encoder = new VideoEncoder({
		output: (c, m) => {
			if (m?.decoderConfig?.description) settings ??= new Uint8Array(new Uint8Array(m.decoderConfig.description as ArrayBuffer)), colors ??= m.decoderConfig.colorSpace ?? undefined;
			const [at, lasts] = times.get(c.timestamp) ?? [Math.round((c.timestamp / 1e6) * SCALE), 0];
			times.delete(c.timestamp), made.add(c, at, lasts), told(at / SCALE / place.seconds);
		}, error: fails
	});
	encoder.configure(how);
	const decoder = new VideoDecoder({ output: (f) => void waits.push(f), error: fails });
	const lasting = new Map<number, number>();                   // by when it is shown, in millionths: which one it is
	decoder.configure(from);
	let last = -1;
	const encode = (f: VideoFrame) => {
		const i = lasting.get(f.timestamp) ?? 0, at = place.of(s.pts[i], s.pts[i] + s.lasts[i]);
		lasting.delete(f.timestamp);
		const tick = Math.round(at * SCALE), timestamp = Math.round(at * 1e6);
		if (at >= 0 && tick > last) {
			// HDR is drawn once, as an ordinary screen would show it. Everything else goes from the decoder to the encoder as it is, which makes it small itself.
			const hdr = /^(hlg|pq)$/.test(String(f.colorSpace.transfer));
			let g = f;
			if (hdr) { canvas ??= new OffscreenCanvas(w, h); canvas.getContext('2d', { alpha: false })!.drawImage(f, 0, 0, w, h); g = new VideoFrame(canvas, { timestamp }); }
			else g = new VideoFrame(f, { timestamp });
			if (at - key >= KEY || first) key = at, first = false, encoder.encode(g, { keyFrame: true });
			else encoder.encode(g, { keyFrame: false });
			times.set(timestamp, [tick, Math.round((s.lasts[i] / t.scale) * SCALE)]), g.close(), last = tick;
		}
		f.close();
	};
	const settle = async (most: number) => { while (!trouble && !gone.aborted && (waits.length || encoder.encodeQueueSize > most)) { if (waits.length && encoder.encodeQueueSize <= 8) encode(waits.shift()!); else await next(encoder); } };
	try {
		const read = feed(t), begins = place.all[0].from, ends = place.all.at(-1)!.to;
		let i = 0;
		for (let k = 0; k < s.count && s.pts[k] <= begins; k++) if (s.key[k]) i = k;                // from the last whole picture before what is shown
		for (let stop = 0; i < s.count && !trouble && !gone.aborted; i++) {
			if (s.key[i] && s.pts[i] >= ends && ++stop) break;
			const b = await read(i), timestamp = Math.round((s.pts[i] / t.scale) * 1e6);
			lasting.set(timestamp, i);
			decoder.decode(new EncodedVideoChunk({ type: s.key[i] ? 'key' : 'delta', timestamp, data: b }));
			while (!trouble && !gone.aborted && decoder.decodeQueueSize > 8) { if (waits.length) await settle(8); else await next(decoder); }
			await settle(8);
		}
		let over = trouble !== undefined;
		if (!over) { const flushed = decoder.flush().then(() => (over = true), (e) => { fails(e), (over = true); }); while (!over && !trouble && !gone.aborted) { await settle(8); await Promise.race([flushed, new Promise((r) => setTimeout(r, 4))]); } await settle(8); }
		if (!trouble && !gone.aborted) await encoder.flush();
		if (trouble) throw trouble;
	} finally { for (const f of waits) f.close(); if (encoder.state !== 'closed') encoder.close(); if (decoder.state !== 'closed') decoder.close(); }
	const n = made.samples;
	if (!settings || !n.count || gone.aborted) return;
	for (let i = 0; i + 1 < n.count; i++) n.lasts[i] = n.dts[i + 1] - n.dts[i];                    // a frame is there until the next one is
	n.lasts[n.count - 1] ||= Math.round(SCALE / rate);
	const wait = n.dts[0] / SCALE, colr = colors?.primaries ? [colour(colors)] : [];
	return { ...t, is: 'avc', codec: named('avc', new Bytes(settings)), settings, store: made.store, scale: SCALE, samples: n, width: w, height: h, wide: w, keeps: colr, shown: [{ wait: wait > 1e-3 ? wait : 0, from: n.dts[0], length: n.end - n.dts[0] }] };
}
function colour(c: VideoColorSpaceInit) {
	const p = { bt709: 1, bt470bg: 5, smpte170m: 6, bt2020: 9, smpte432: 12 }[c.primaries as string] ?? 2, x = { bt709: 1, smpte170m: 6, linear: 8, 'iec61966-2-1': 13, pq: 16, hlg: 18 }[c.transfer as string] ?? 2, m = { rgb: 0, bt709: 1, bt470bg: 5, smpte170m: 6, 'bt2020-ncl': 9 }[c.matrix as string] ?? 2;
	return new Uint8Array([0, 0, 0, 19, 0x63, 0x6f, 0x6c, 0x72, 0x6e, 0x63, 0x6c, 0x78, 0, p, 0, x, 0, m, c.fullRange ? 128 : 0]);
}

// ---- sound

/** Plain sound, as it was written, as numbers from -1 to 1, a channel after the other. */
function heard(is: string, b: Uint8Array, channels: number): Float32Array<ArrayBuffer>[] {
	const law = is === 'ulaw' || is === 'alaw', [, how, bits_, end] = /^([suf])(\d+)(le|be)?$/.exec(is) ?? ['', 's', '8', ''], bytes = law ? 1 : Number(bits_) / 8, n = Math.floor(b.length / bytes / channels), v = new DataView(b.buffer, b.byteOffset, b.length), le = end === 'le';
	if (is === 's16le') { const all = new Int16Array(b.slice(0, n * 2 * channels).buffer); return Array.from({ length: channels }, (_, c) => { const out = new Float32Array(n); for (let i = 0, p = c; i < n; i++, p += channels) out[i] = all[p] / 32768; return out; }); }
	const one = (p: number): number => {
		if (is === 'ulaw') { const x = ~b[p] & 255, m = (((x & 15) << 3) + 132) << ((x >> 4) & 7); return (x & 128 ? 132 - m : m - 132) / 32768; }
		if (is === 'alaw') { const x = b[p] ^ 0x55, e = (x >> 4) & 7, m = e ? (((x & 15) << 4) + 264) << (e - 1) : ((x & 15) << 4) + 8; return (x & 128 ? m : -m) / 32768; }
		if (how === 'f') return bytes === 8 ? v.getFloat64(p, le) : v.getFloat32(p, le);
		if (bytes === 1) return how === 'u' ? (b[p] - 128) / 128 : v.getInt8(p) / 128;
		if (bytes === 2) return v.getInt16(p, le) / 32768;
		if (bytes === 3) return (le ? (v.getInt8(p + 2) << 16) | v.getUint16(p, true) : (v.getInt8(p) << 16) | v.getUint16(p + 1)) / 8388608;
		return v.getInt32(p, le) / 2147483648;
	};
	return Array.from({ length: channels }, (_, c) => { const out = new Float32Array(n); for (let i = 0, p = c * bytes; i < n; i++, p += bytes * channels) out[i] = one(p); return out; });
}
/** Several channels as two, each at the strength it has in a room; one stays one. */
function mixed(all: Float32Array<ArrayBuffer>[]): Float32Array<ArrayBuffer>[] {
	if (all.length <= 2) return all;
	const [l, r, c, , ...around] = all, half = Math.SQRT1_2, norm = 1 / (1 + half + (around.length ? half : 0)), to = (side: Float32Array, k: number) => side.map((x, i) => (x + half * (c?.[i] ?? 0) + half * (around[k]?.[i] ?? around[0]?.[i] ?? 0)) * norm);
	return [to(l, 0), to(r, 1)];
}
/** From one rate to another, by a windowed sinc: nothing above what the new rate can say is folded down into it. */
class Resampler {
	private had: Float32Array<ArrayBuffer>;
	private at = 0;
	private seen = 0;
	private static readonly HALF = 16;
	private readonly table: Float32Array;
	private readonly step: number;
	private readonly reach: number;
	constructor(from: number, to: number) {
		this.step = from / to;
		const cut = Math.min(1, to / from) * 0.95;
		this.reach = Math.ceil(Resampler.HALF / Math.min(1, to / from));
		this.table = new Float32Array(this.reach * 512 + 2);
		for (let i = 0; i < this.table.length; i++) { const x = i / 512, w = x / this.reach; this.table[i] = w >= 1 ? 0 : (x ? Math.sin(Math.PI * x * cut) / (Math.PI * x) : cut) * (0.42 + 0.5 * Math.cos(Math.PI * w) + 0.08 * Math.cos(2 * Math.PI * w)); }
		this.had = new Float32Array(this.reach), this.seen = -this.reach;
	}
	push(more: Float32Array, ends = false) {
		const all = new Float32Array(this.had.length + more.length + (ends ? this.reach : 0));
		all.set(this.had), all.set(more, this.had.length);
		const out = new Float32Array(Math.max(0, Math.ceil((all.length - this.reach + this.seen) / this.step - this.at) + 1));
		let n = 0;
		for (; ; this.at++) {
			const x = this.at * this.step - this.seen, i = Math.floor(x);
			if (i + this.reach >= all.length) break;
			let sum = 0;
			for (let k = i - this.reach + 1; k <= i + this.reach; k++) if (k >= 0) sum += all[k] * this.table[Math.round(Math.abs(x - k) * 512)];
			out[n++] = sum;
		}
		const keep = Math.max(0, Math.floor(this.at * this.step - this.seen) - this.reach);
		this.had = all.slice(keep), this.seen += keep;
		return out.subarray(0, n);
	}
}
/** How late this machine's AAC is, in frames of sound: a click goes through its encoder and back. Nobody says, and every maker's is another. */
async function lateness(how: AudioEncoderConfig): Promise<number> {
	const N = 8192, AT = 4096, data = new Float32Array(N * how.numberOfChannels), chunks: EncodedAudioChunk[] = [], heard = new Float32Array(N * 2);
	let settings: AllowSharedBufferSource | undefined, trouble = false, at = 0;
	for (let c = 0; c < how.numberOfChannels; c++) data[c * N + AT] = 1;
	const e = new AudioEncoder({ output: (c, m) => { chunks.push(c), settings ??= m?.decoderConfig?.description; }, error: () => (trouble = true) });
	e.configure(how), e.encode(new AudioData({ format: 'f32-planar', sampleRate: how.sampleRate, numberOfChannels: how.numberOfChannels, numberOfFrames: N, timestamp: 0, data })), await e.flush(), e.close();
	const d = new AudioDecoder({ output: (a) => { const n = Math.min(a.numberOfFrames, heard.length - at); if (n > 0) a.copyTo(heard.subarray(at), { planeIndex: 0, format: 'f32-planar', frameCount: n }), at += n; a.close(); }, error: () => (trouble = true) });
	d.configure({ codec: how.codec, sampleRate: how.sampleRate, numberOfChannels: how.numberOfChannels, description: settings });
	for (const c of chunks) d.decode(c);
	await d.flush(), d.close();
	const loud = heard.reduce((m, x, i) => (Math.abs(x) > Math.abs(heard[m]) ? i : m), 0);
	return !trouble && loud >= AT && loud < AT + 4096 ? loud - AT : 0;
}
export async function sound(t: Track, told: (part: number) => void, gone: AbortSignal): Promise<Track | undefined> {
	const s = t.samples, place = placed(t), plain = /^([suf]\d+(le|be)?|[ua]law)$/.test(t.is), channels = Math.min(t.channels || 2, 2), rate = [44100, 48000].includes(t.rate) ? t.rate : 48000;
	const how: AudioEncoderConfig = { codec: 'mp4a.40.2', sampleRate: rate, numberOfChannels: channels, bitrate: channels === 1 ? 96000 : 160000 };
	if (!t.is || !(await AudioEncoder.isConfigSupported(how)).supported) return;
	const late = lateness(how).catch(() => 0), made = new Made(), FRAME = 1024, again = rate === t.rate ? undefined : Array.from({ length: channels }, () => new Resampler(t.rate, rate));
	let settings: Uint8Array<ArrayBuffer> | undefined, trouble: unknown, wrote = 0, count = 0;
	const fails = (e: unknown) => void (trouble ??= e);
	const encoder = new AudioEncoder({ output: (c, m) => { if (m?.decoderConfig?.description) settings ??= new Uint8Array(new Uint8Array(m.decoderConfig.description as ArrayBuffer)); made.add(c, count++ * FRAME, FRAME), told((count * FRAME) / rate / place.seconds); }, error: fails });
	encoder.configure(how);
	let hold = Array.from({ length: channels }, () => new Float32Array(16384)), held = 0;
	const flush = () => {
		if (!held) return;
		const data = new Float32Array(held * channels);
		hold.forEach((c, i) => data.set(c.subarray(0, held), i * held));
		encoder.encode(new AudioData({ format: 'f32-planar', sampleRate: rate, numberOfChannels: channels, numberOfFrames: held, timestamp: Math.round((wrote / rate) * 1e6), data })), wrote += held, held = 0;
	};
	const write = (all: Float32Array[], n = all[0].length) => { for (let i = 0; i < n; ) { const k = Math.min(n - i, hold[0].length - held); hold.forEach((c, j) => c.set(all[Math.min(j, all.length - 1)].subarray(i, i + k), held)), held += k, i += k; if (held === hold[0].length) flush(); } };
	let filled = 0;                                             // of the film's time, in frames at the rate it had
	/** Where it belongs: silence where there is none, and nothing twice. */
	const lay = (all: Float32Array<ArrayBuffer>[], tick: number) => {
		const n = all[0].length;
		for (const p of place.all) {
			const starts = p.at + (tick - p.from) / t.scale, at = Math.round(starts * t.rate), from = Math.round(p.at * t.rate), to = Math.round((p.at + (p.to - p.from) / t.scale) * t.rate);
			let a = Math.max(at, from), b = Math.min(at + n, to);
			if (Math.abs(a - filled) <= t.rate / 50 && a > from) a = filled;                               // times are rounded: it goes on where it was
			a = Math.max(a, filled);
			if (b <= a) continue;
			const push = (x: Float32Array<ArrayBuffer>[]) => (again ? write(again.map((r, i) => r.push(x[Math.min(i, x.length - 1)]))) : write(x));
			for (let gap = a - filled; gap > 0; gap -= 16384) push(Array.from({ length: channels }, () => new Float32Array(Math.min(gap, 16384))));
			push(all.map((c) => c.subarray(a - at, b - at) as Float32Array<ArrayBuffer>)), filled = b;
		}
	};
	const read = feed(t);
	const pace = async () => { while (!trouble && !gone.aborted && encoder.encodeQueueSize > 512) await next(encoder); };
	try {
		if (plain) for (let i = 0; i < s.count && !trouble && !gone.aborted; i++) lay(mixed(heard(t.is, await read(i), t.channels)), s.pts[i]), await pace();
		else {
			const from: AudioDecoderConfig = { codec: t.codec, sampleRate: t.rate, numberOfChannels: t.channels || 2, description: t.settings };
			if (!(await AudioDecoder.isConfigSupported(from).catch(() => ({ supported: false }))).supported) return;
			let started = -1, seen = 0;
			const decoder = new AudioDecoder({
				output: (a) => {
					const n = a.numberOfFrames, all = Array.from({ length: a.numberOfChannels }, (_, c) => { const x = new Float32Array(n); a.copyTo(x, { planeIndex: c, format: 'f32-planar' }); return x; });
					if (a.sampleRate !== t.rate && !seen) t.rate = a.sampleRate;                                // HE-AAC sounds at twice what it says
					// Counted from the last time that was off by more than rounding: its own times are only so exact.
					const said = (a.timestamp / 1e6) * t.rate;
					if (started < 0 || Math.abs(started + seen - said) > t.rate / 20) started = said, seen = 0;
					lay(mixed(all), ((started + seen) / t.rate) * t.scale), seen += n, a.close();
				}, error: fails
			});
			decoder.configure(from);
			for (let i = 0; i < s.count && !trouble && !gone.aborted; i++) {
				decoder.decode(new EncodedAudioChunk({ type: 'key', timestamp: Math.round((s.pts[i] / t.scale) * 1e6), data: await read(i) }));
				while (!trouble && !gone.aborted && decoder.decodeQueueSize > 512) await next(decoder);
				await pace();
			}
			if (!trouble && !gone.aborted) await decoder.flush();
			if (decoder.state !== 'closed') decoder.close();
		}
		if (trouble) throw trouble;
		if (gone.aborted) return;
		if (again) write(again.map((r) => r.push(new Float32Array(), true)));
		const shown = wrote + held, off = await late;
		write(hold.map(() => new Float32Array(off + FRAME)));       // the end comes out as late as the beginning
		flush(), await encoder.flush();
		if (trouble) throw trouble;
		if (!settings || !made.samples.count || !RATES.includes(rate)) return;
		return { ...t, is: 'aac', codec: 'mp4a.40.2', settings, store: made.store, scale: rate, samples: made.samples, rate, channels, shown: [{ wait: 0, from: off, length: Math.min(shown, made.samples.end - off) }] };
	} finally { if (encoder.state !== 'closed') encoder.close(); }
}
