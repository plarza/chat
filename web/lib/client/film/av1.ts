// The pictures of a film anew as AV1, by our own encoder. Nothing is shared between threads: the film is cut in stretches that each begin with a whole picture, and
// every hand decodes and makes one after another. They come out in order, piece by piece, so what is made can be sent while the rest is.
import { Bytes } from '../bytes.ts';
import { named, Samples, type Track } from './track.ts';

export interface Stretch {
	module: WebAssembly.Module; number: number;
	from: VideoDecoderConfig; store: Blob;
	/** Where each lies in `store`, and when it is shown, in millionths; and those of them that are wanted. */
	chunks: { at: number; size: number; time: number; key: boolean }[]; times: number[];
	wide: number; high: number;
	/** Pictures in a thousand seconds. */
	rate: number;
	pace: { quality: number; effort: number };
}
type Said = { stretch: number; bytes?: Uint8Array<ArrayBuffer>; key?: boolean; over?: boolean; given?: number; settings?: Uint8Array<ArrayBuffer>; error?: string };

/** Of 255 steps, less is finer: as good to look at as what the phone's own chip makes. */
export const FINE = 110;
let encoder: Promise<WebAssembly.Module> | undefined;
export const module = () => (encoder ??= WebAssembly.compileStreaming(fetch(new URL('film.wasm', self.location.href))));

/** `each`: a group of pictures as soon as it and all before it are made. */
export async function pictures(t: Track, told: (part: number) => void, gone: AbortSignal, each?: (bytes: Uint8Array<ArrayBuffer>[], first: number) => void, hands = Math.min(Math.max(navigator.hardwareConcurrency - 1, 1), 16)): Promise<Track | undefined> {
	const s = t.samples, k = Math.min(1, 1080 / Math.min(t.wide, t.height), 1920 / Math.max(t.wide, t.height)), even = (n: number) => Math.max(2, Math.round((n * k) / 2) * 2), wide = even(t.wide), high = even(t.height), SCALE = 90000;
	const from: VideoDecoderConfig = { codec: t.codec, codedWidth: t.width, codedHeight: t.height, description: t.settings };
	if (!(await VideoDecoder.isConfigSupported(from).catch(() => ({ supported: false }))).supported) return;
	// What is shown, in that order: each once, when it is.
	const micro = (i: number) => Math.round((s.pts[i] / t.scale) * 1e6), shown: { i: number; at: number }[] = [];
	{
		const order = Array.from({ length: s.count }, (_, i) => i).sort((a, b) => s.pts[a] - s.pts[b]);
		let at = 0;
		for (const p of t.shown) {
			at += p.wait;
			for (const i of order) { const tick = s.pts[i]; if (tick < p.from + p.length && tick + s.lasts[i] > p.from) { const when = at + Math.max(tick - p.from, 0) / t.scale; if (!shown.length || Math.round(when * SCALE) > shown.at(-1)!.at) shown.push({ i, at: Math.round(when * SCALE) }); } }
			at += p.length / t.scale;
		}
	}
	const n = shown.length;
	if (!n) return;
	const seconds = shown.length > 1 ? ((shown.at(-1)!.at - shown[0].at) / SCALE) * (n / (n - 1)) : 1 / 30, rate = Math.min(Math.max(n / Math.max(seconds, 1e-3), 1), 240);
	// Each hand holds some thirty pictures, 256 bytes for every sample of luma: all of them, half of the memory at most.
	hands = Math.max(1, Math.min(hands, Math.floor((((navigator as { deviceMemory?: number }).deviceMemory ?? 8) * 2 ** 29) / (wide * high * 256))));
	// A whole picture and some groups of sixteen, so that every hand has a stretch.
	const long = 1 + 16 * Math.min(Math.max(Math.floor((n / hands - 1) / 16), 1), 7), count = Math.ceil(n / long), wasm = await module();
	const stretch = (number: number): Stretch => {
		const own = shown.slice(number * long, (number + 1) * long), first = Math.min(...own.map((x) => x.i)), last = Math.max(...own.map((x) => x.i));
		let begin = first;
		while (begin > 0 && !s.key[begin]) begin--;
		// A picture that is shown first may be decoded after some that need the whole one before it.
		if (own.some((x) => s.pts[x.i] < s.pts[begin])) { begin--; while (begin > 0 && !s.key[begin]) begin--; }
		let low = Infinity, high_ = 0;
		for (let i = Math.max(begin, 0); i <= last; i++) low = Math.min(low, s.at[i]), high_ = Math.max(high_, s.at[i] + s.size[i]);
		const chunks = [];
		for (let i = Math.max(begin, 0); i <= last; i++) chunks.push({ at: s.at[i] - low, size: s.size[i], time: micro(i), key: !!s.key[i] });
		return { module: wasm, number, from, store: t.store.slice(low, high_), chunks, times: own.map((x) => micro(x.i)), wide, high, rate: Math.round(rate * 1000), pace: { quality: FINE, effort: 0 } };
	};
	const made: { bytes: Uint8Array<ArrayBuffer>; key: boolean }[][] = Array.from({ length: count }, () => []), over = new Array<boolean>(count).fill(false), workers: Worker[] = [];
	let next = 0, out = 0, done = 0, sent = 0, settings: Uint8Array<ArrayBuffer> | undefined;
	try {
		await new Promise<void>((yes, no) => {
			gone.addEventListener('abort', () => no(new Error('given up')), { once: true });
			const give = (w: Worker) => { if (next < count) w.postMessage(stretch(next++)); };
			for (let h = 0; h < Math.min(hands, count); h++) {
				const w = new Worker(new URL('./av1.worker.ts', import.meta.url), { type: 'module' });
				workers.push(w), (w.onerror = (e) => no(new Error(e.message)));
				w.onmessage = ({ data: d }: MessageEvent<Said>) => {
					if (d.error) return no(new Error(d.error));
					if (d.bytes) made[d.stretch].push({ bytes: d.bytes, key: !!d.key }), told(++done / n);
					if (d.over) over[d.stretch] = true, settings ??= d.settings, give(w);
					// In order: all there is of the stretch whose turn it is.
					if (each) for (; out < count; out++, sent = 0) { const ready = made[out].slice(sent); if (ready.length) each(ready.map((x) => x.bytes), out * long + sent), sent += ready.length; if (!over[out]) break; }
					if (over.every(Boolean)) yes();
				};
				give(w);
			}
		});
	} finally { for (const w of workers) w.terminate(); }
	const all = made.flat(), samples = new Samples();
	if (!settings || all.length !== n || gone.aborted) return;
	let at = 0;
	all.forEach(({ bytes, key }, i) => { const lasts = i + 1 < n ? shown[i + 1].at - shown[i].at : Math.round(SCALE / rate); samples.add(at, bytes.length, shown[i].at, shown[i].at, lasts, key), at += bytes.length; });
	const wait = shown[0].at / SCALE, colr = new Uint8Array([0, 0, 0, 19, 0x63, 0x6f, 0x6c, 0x72, 0x6e, 0x63, 0x6c, 0x78, 0, 1, 0, 1, 0, 1, 0]);
	return { ...t, is: 'av1', codec: named('av1', new Bytes(settings)), settings, store: new Blob(all.map((x) => x.bytes)), scale: SCALE, samples, width: wide, height: high, wide, keeps: [colr], shown: [{ wait: wait > 1e-3 ? wait : 0, from: shown[0].at, length: samples.end - shown[0].at }] };
}
