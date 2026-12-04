// SVT-AV1 as mediabunny's AV1 encoder: 10-bit 4:2:0 in BT.709, as the iPhone's VideoEncoding.swift.
// Browsers' own AV1 encoders work at 8 bits, at which a dark, smooth gradient (a wall at night)
// breaks into blocks at any bitrate worth sending.
//
// WebAssembly with threads (scripts/svtav1/build.sh), so it needs SharedArrayBuffer: it runs in
// video.worker.ts, started by static/encode.html, which is served with Document-Isolation-Policy.

import { CustomVideoEncoder, EncodedPacket, type VideoSample } from 'mediabunny';

interface Module {
	_enc_open(width: number, height: number, fpsNum: number, fpsDen: number, keyint: number, threads: number): number;
	_enc_header(enc: number, out: number, cap: number): number;
	_enc_send(enc: number, y: number, u: number, v: number, pts: number): number;
	_enc_finish(enc: number): number;
	_enc_packet(enc: number, wait: number, info: number): number;
	_enc_close(enc: number): void;
	_malloc(n: number): number;
	_free(p: number): void;
}

const PAGE = 65536;
// Its memory is ours, so its views can be made afresh after it grows (from any of its threads).
const memory = new WebAssembly.Memory({ initial: (256 << 20) / PAGE, maximum: 65536, shared: true });
let loaded: Promise<Module> | undefined;
const load = () =>
	(loaded ??= import(/* @vite-ignore */ new URL('/svtav1/svtav1.js', location.origin).href).then((m: { default: (o: object) => Promise<Module> }) =>
		m.default({ wasmMemory: memory, printErr: (s: string) => console.warn('[svtav1]', s) })
	));

/** Whether this context can run it. */
export const canSvtAv1 = () => typeof SharedArrayBuffer === 'function' && self.crossOriginIsolated === true;

export class SvtAv1Encoder extends CustomVideoEncoder {
	static override supports(codec: string) {
		return codec === 'av1' && canSvtAv1();
	}

	private m!: Module;
	private enc = 0;
	private y = 0;
	private u = 0;
	private v = 0;
	private info = 0;
	private width = 0;
	private height = 0;
	private frame = 0;
	private codecString = '';
	private described = false;

	async init() {
		this.m = await load();
		const { width, height } = this.config;
		this.width = width;
		this.height = height;
		const fps = this.config.framerate && this.config.framerate > 0 ? this.config.framerate : 30;
		this.frame = 1 / fps;
		// SVT-AV1's level of parallelism: it makes some 25 threads a level, and its pool holds 64.
		const threads = 2;
		this.enc = this.m._enc_open(width, height, Math.round(fps * 1000), 1000, Math.max(1, Math.round(fps * 2)), threads);
		if (!this.enc) throw new Error('SVT-AV1 refused the configuration');
		this.y = this.m._malloc(width * height * 2);
		this.u = this.m._malloc((width * height) / 2);
		this.v = this.m._malloc((width * height) / 2);
		this.info = this.m._malloc(24);
		const cap = 1024, out = this.m._malloc(cap);
		const n = this.m._enc_header(this.enc, out, cap);
		const header = n > 0 ? new Uint8Array(memory.buffer, out, n).slice() : new Uint8Array();
		this.m._free(out);
		this.codecString = `av01.0.${String(sequenceLevel(header)).padStart(2, '0')}M.10`;
	}

	async encode(sample: VideoSample) {
		await this.planes(sample);
		if (!this.m._enc_send(this.enc, this.y, this.u, this.v, Math.round(sample.timestamp * 1e6))) throw new Error('SVT-AV1 refused a picture');
		this.drain(false);
	}

	async flush() {
		if (!this.m._enc_finish(this.enc)) throw new Error('SVT-AV1 refused the end');
		this.drain(true);
	}

	close() {
		if (!this.enc) return;
		this.m._enc_close(this.enc);
		for (const p of [this.y, this.u, this.v, this.info]) this.m._free(p);
		this.enc = 0;
	}

	/** What's ready (`wait`: everything, waiting for it). */
	private drain(wait: boolean) {
		for (;;) {
			const r = this.m._enc_packet(this.enc, wait ? 1 : 0, this.info);
			if (r === 0) return;
			if (r < 0) throw new Error('SVT-AV1 failed');
			const [ptr, len, lo, hi, key, eos] = new Int32Array(memory.buffer, this.info, 6);
			if (len > 0) {
				const data = new Uint8Array(memory.buffer, ptr, len).slice();
				const pts = (hi * 2 ** 32 + (lo >>> 0)) / 1e6;
				const packet = new EncodedPacket(data, key ? 'key' : 'delta', pts, this.frame);
				if (this.described) this.onPacket(packet);
				else {
					this.described = true;
					this.onPacket(packet, {
						decoderConfig: {
							codec: this.codecString,
							codedWidth: this.width,
							codedHeight: this.height,
							colorSpace: { primaries: 'bt709', transfer: 'bt709', matrix: 'bt709', fullRange: false }
						}
					});
				}
			}
			if (eos) return;
		}
	}

	/** The picture into the encoder's three 10-bit planes. */
	private async planes(sample: VideoSample) {
		const { width: w, height: h } = this;
		const cw = w / 2, ch = h / 2;
		const Y = new Uint16Array(memory.buffer, this.y, w * h);
		const U = new Uint16Array(memory.buffer, this.u, cw * ch);
		const V = new Uint16Array(memory.buffer, this.v, cw * ch);
		const format = sample.format;
		if ((format === 'I420' || format === 'NV12' || format === 'I420P10') && sample.visibleRect.width === w && sample.visibleRect.height === h) {
			const buf = new Uint8Array(sample.allocationSize());
			const layout = await sample.copyTo(buf);
			if (format === 'I420P10') {
				const at = (p: number) => new Uint16Array(buf.buffer, layout[p].offset, (buf.byteLength - layout[p].offset) >> 1);
				const [py, pu, pv] = [at(0), at(1), at(2)];
				const [sy, su, sv] = [layout[0].stride >> 1, layout[1].stride >> 1, layout[2].stride >> 1];
				for (let r = 0; r < h; r++) Y.set(py.subarray(r * sy, r * sy + w), r * w);
				for (let r = 0; r < ch; r++) {
					U.set(pu.subarray(r * su, r * su + cw), r * cw);
					V.set(pv.subarray(r * sv, r * sv + cw), r * cw);
				}
				return;
			}
			const sy = layout[0].stride;
			for (let r = 0; r < h; r++) {
				const s = layout[0].offset + r * sy, d = r * w;
				for (let c = 0; c < w; c++) Y[d + c] = buf[s + c] << 2;
			}
			if (format === 'I420') {
				const [ou, su, ov, sv] = [layout[1].offset, layout[1].stride, layout[2].offset, layout[2].stride];
				for (let r = 0; r < ch; r++) {
					const d = r * cw;
					for (let c = 0; c < cw; c++) {
						U[d + c] = buf[ou + r * su + c] << 2;
						V[d + c] = buf[ov + r * sv + c] << 2;
					}
				}
			} else {
				const [o, s] = [layout[1].offset, layout[1].stride];
				for (let r = 0; r < ch; r++) {
					const d = r * cw, row = o + r * s;
					for (let c = 0; c < cw; c++) {
						U[d + c] = buf[row + 2 * c] << 2;
						V[d + c] = buf[row + 2 * c + 1] << 2;
					}
				}
			}
			return;
		}
		// Anything else (a drawn, resized picture is RGB): drawn at size, made BT.709 studio range.
		const canvas = new OffscreenCanvas(w, h);
		const ctx = canvas.getContext('2d', { willReadFrequently: true })!;
		sample.draw(ctx, 0, 0, w, h);
		const px = ctx.getImageData(0, 0, w, h).data;
		for (let r = 0; r < h; r++) {
			for (let c = 0; c < w; c++) {
				const i = (r * w + c) * 4;
				Y[r * w + c] = luma(px[i], px[i + 1], px[i + 2]);
			}
		}
		for (let r = 0; r < ch; r++) {
			for (let c = 0; c < cw; c++) {
				let R = 0, G = 0, B = 0;
				for (const [dr, dc] of [[0, 0], [0, 1], [1, 0], [1, 1]]) {
					const i = ((2 * r + dr) * w + 2 * c + dc) * 4;
					R += px[i];
					G += px[i + 1];
					B += px[i + 2];
				}
				const [cb, cr] = chroma(R / 4, G / 4, B / 4);
				U[r * cw + c] = cb;
				V[r * cw + c] = cr;
			}
		}
	}
}

// BT.709, 8-bit RGB to 10-bit studio-range YCbCr.
const luma = (r: number, g: number, b: number) => Math.round(64 + (876 * (0.2126 * r + 0.7152 * g + 0.0722 * b)) / 255);
function chroma(r: number, g: number, b: number): [number, number] {
	const y = 0.2126 * r + 0.7152 * g + 0.0722 * b;
	return [Math.round(512 + (896 * (b - y)) / 1.8556 / 255), Math.round(512 + (896 * (r - y)) / 1.5748 / 255)];
}

/** The first operating point's level, from a sequence header OBU (AV1 5.5), for the codec string. */
export function sequenceLevel(obus: Uint8Array): number {
	let i = 0;
	while (i < obus.length) {
		const head = obus[i];
		const type = (head >> 3) & 0x0f, ext = (head & 0x04) !== 0, sized = (head & 0x02) !== 0;
		i += 1 + (ext ? 1 : 0);
		let size = obus.length - i;
		if (sized) {
			size = 0;
			for (let shift = 0; i < obus.length; shift += 7) {
				const b = obus[i++];
				size |= (b & 0x7f) << shift;
				if (!(b & 0x80)) break;
			}
		}
		if (type === 1) {
			let bit = i * 8;
			const read = (n: number) => {
				let v = 0;
				for (let k = 0; k < n; k++, bit++) v = (v << 1) | ((obus[bit >> 3] >> (7 - (bit & 7))) & 1);
				return v;
			};
			read(3); // profile
			read(1); // still picture
			if (read(1)) return read(5); // reduced header
			let decoderModel = 0;
			if (read(1)) {
				read(32);
				read(32);
				if (read(1)) {
					let zeros = 0;
					while (!read(1) && zeros < 32) zeros++;
					read(zeros);
				}
				decoderModel = read(1);
				if (decoderModel) read(5 + 32 + 5 + 5);
			}
			read(1); // initial display delay present
			read(5); // operating points - 1
			read(12); // idc
			return read(5);
		}
		i += size;
	}
	return 8; // 4.0, for 1080p
}
