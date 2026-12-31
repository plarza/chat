// One hand of av1.ts: a stretch of the film decoded by Chrome and made AV1 by our own encoder (web/film), in a module of its own.
import type { Stretch } from './av1.ts';

interface Film {
	memory: WebAssembly.Memory;
	_initialize?(): void;
	room(size: number): number;
	start(wide: number, high: number, rate: number, per: number, quality: number, effort: number, matrix: number, full: number): void;
	pace(quality: number, effort: number): void;
	give(y: number, u: number, v: number, ys: number, uvs: number, step: number, deep: number, number: number): void;
	stop(): void;
	take(wait: number): number;
	taken(): number;
	is_key(): number;
	settings(): number;
	settings_at(): number;
}
let film: Film | undefined, at = 0, size = 0, pace: { quality: number; effort: number };

async function begun(module: WebAssembly.Module) {
	if (film) return film;
	const none = new Proxy({}, { get: (_, name) => (...a: number[]) => { if (name === 'proc_exit') throw new Error('the encoder gave up'); if (name === 'fd_write') return new DataView(film!.memory.buffer).setUint32(a[3], 0, true), 8; return name === 'clock_time_get' ? 0 : 52; } });
	const needs: WebAssembly.Imports = {};
	for (const i of WebAssembly.Module.imports(module)) needs[i.module] ??= none as WebAssembly.ModuleImports;
	film = (await WebAssembly.instantiate(module, needs)).exports as unknown as Film;
	film._initialize?.();
	return film;
}

async function make(s: Stretch) {
	const f = await begun(s.module);
	let trouble: unknown, given = 0, canvas: OffscreenCanvas | undefined, began = false, wide = s.wide, high = s.high;
	const waits: VideoFrame[] = [], fails = (e: unknown) => void (trouble ??= e);
	const take = (wait: number) => {
		for (let n; (n = f.take(wait)); ) {
			const bytes = new Uint8Array(f.memory.buffer).slice(f.taken(), f.taken() + n);
			self.postMessage({ stretch: s.number, bytes, key: !!f.is_key() }, { transfer: [bytes.buffer] });
		}
	};
	const put = async (frame: VideoFrame) => {
		// What has to be smaller, turned to ordinary light, or is laid out in another way than ours is drawn once; all else is copied as it is.
		const hdr = /^(hlg|pq)$/.test(String(frame.colorSpace.transfer)), fits = frame.displayWidth === wide && frame.displayHeight === high && frame.visibleRect?.width === wide && frame.visibleRect.height === high;
		let v = frame;
		if (hdr || !fits || !/^(NV12|I420|I420P10)$/.test(String(frame.format))) {
			canvas ??= new OffscreenCanvas(wide, high);
			canvas.getContext('2d', { alpha: false, desynchronized: true })!.drawImage(frame, 0, 0, wide, high);
			v = new VideoFrame(canvas, { timestamp: 0 });
		}
		const planar = /^(NV12|I420|I420P10)$/.test(String(v.format)), need = planar ? v.allocationSize() : (wide * high * 3) / 2 + wide * high * 4;
		if (need > size) at = f.room((size = need));
		const color = v.colorSpace, matrix = planar ? ({ bt709: 1, bt470bg: 5, smpte170m: 6 }[String(color.matrix)] ?? 1) : 1;
		if (!began) began = true, f.start(wide, high, s.rate, 1000, pace.quality, pace.effort, matrix, planar && color.fullRange ? 1 : 0);
		f.pace(pace.quality, pace.effort);
		if (planar) {
			const p = await v.copyTo(new Uint8Array(f.memory.buffer, at, need));
			const deep = String(v.format) === 'I420P10' ? 1 : 0, two = v.format === 'NV12';
			f.give(at + p[0].offset, at + p[1].offset, two ? at + p[1].offset + 1 : at + p[2].offset, p[0].stride, p[1].stride, two ? 2 : 1, deep, given++);
		} else {
			const rgba = new Uint8ClampedArray(wide * high * 4);
			await v.copyTo(rgba, { format: 'RGBA' });
			const { planes } = await import('../avif.ts'), all = planes(rgba, wide, high).colour, y = wide * high;
			new Uint8Array(f.memory.buffer, at, all.length).set(all);
			f.give(at, at + y, at + y * 1.25, wide, wide / 2, 1, 0, given++);
		}
		if (v !== frame) v.close();
		frame.close(), take(0);
	};
	const next = (c: EventTarget) => new Promise<void>((yes) => c.addEventListener('dequeue', () => yes(), { once: true }));
	const wanted = new Set(s.times), decoder = new VideoDecoder({ output: (v) => { if (wanted.has(v.timestamp)) waits.push(v); else v.close(); }, error: fails });
	decoder.configure(s.from);
	try {
		// Its bytes in one go: a stretch is a second or two.
		const all = new Uint8Array(await s.store.arrayBuffer());
		for (const c of s.chunks) {
			decoder.decode(new EncodedVideoChunk({ type: c.key ? 'key' : 'delta', timestamp: c.time, data: all.subarray(c.at, c.at + c.size) }));
			while (!trouble && (waits.length || decoder.decodeQueueSize > 4)) { if (waits.length) await put(waits.shift()!); else await next(decoder); }
		}
		let over = false;
		const ends = decoder.flush().then(() => (over = true), (e) => { fails(e), (over = true); });
		while (!over && !trouble) { if (waits.length) await put(waits.shift()!); else await Promise.race([ends, new Promise((r) => setTimeout(r, 1))]); }
		while (!trouble && waits.length) await put(waits.shift()!);
		if (trouble) throw trouble;
		if (!began) throw new Error('no picture came out');
		f.stop(), take(1);
		const settings = new Uint8Array(f.memory.buffer).slice(f.settings_at(), f.settings_at() + f.settings()), n = f.settings();
		self.postMessage({ stretch: s.number, over: true, given, settings: new Uint8Array(f.memory.buffer).slice(f.settings_at(), f.settings_at() + n) ?? settings });
	} finally { for (const v of waits) v.close(); if (decoder.state !== 'closed') decoder.close(); }
}

self.onmessage = async ({ data }: MessageEvent<Stretch | { pace: { quality: number; effort: number } }>) => {
	if (!('module' in data)) return void (pace = data.pace);
	pace = data.pace;
	try { await make(data); } catch (error) { self.postMessage({ stretch: data.number, error: String(error) }); }
};
