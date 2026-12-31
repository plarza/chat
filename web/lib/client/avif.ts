// AVIF from raw pixels. The picture is one AV1 frame, which Chrome encodes itself; what is round it is written here.

/** Of AV1's 255 steps: as sharp as libavif's 62 of 100, at the same size. */
const FINE = 98;
/** Transparency's edges show every step. */
const ALPHA = 24;

const u16 = (n: number) => [(n >> 8) & 255, n & 255], u32 = (n: number) => [...u16(n >>> 16), ...u16(n)], letters = (s: string) => [...s].map((c) => c.charCodeAt(0));
const box = (name: string, ...parts: ArrayLike<number>[]) => {
	const out = new Uint8Array(parts.reduce((n, p) => n + p.length, 8));
	out.set(u32(out.length)), out.set(letters(name), 4);
	let at = 8;
	for (const p of parts) out.set(p, at), (at += p.length);
	return out;
};
const full = (name: string, version: number, flags: number, ...parts: ArrayLike<number>[]) => box(name, [version, 0, 0, flags], ...parts);

/** BT.601 over all 256 steps, colour at half size: `pixels` as I420, and its transparency as another if it has any. */
export function planes(pixels: Uint8ClampedArray, w: number, h: number) {
	const cw = (w + 1) >> 1, ch = (h + 1) >> 1, size = w * h, cb = size, cr = size + cw * ch, colour = new Uint8Array(size + 2 * cw * ch);
	const p = new Uint32Array(pixels.buffer, pixels.byteOffset, size);
	let clear = 0xff;
	for (let y = 0; y < h; y += 2) {
		const top = y * w, low = y + 1 < h ? top + w : top;
		for (let x = 0, c = (y >> 1) * cw; x < w; x += 2, c++) {
			const right = x + 1 < w ? 1 : 0, a = p[top + x], b = p[top + x + right], d = p[low + x], e = p[low + x + right];
			clear &= (a & b & d & e) >>> 24;
			const luma = (n: number) => (19595 * (n & 255) + 38470 * ((n >> 8) & 255) + 7471 * ((n >> 16) & 255) + 32768) >> 16;
			colour[low + x] = luma(d), colour[low + x + right] = luma(e), colour[top + x] = luma(a), colour[top + x + right] = luma(b);
			// Four of them at once: two sums of up to 1020 beside each other.
			const rb = (a & 0xff00ff) + (b & 0xff00ff) + (d & 0xff00ff) + (e & 0xff00ff), r = rb & 0xffff, blue = rb >>> 16, g = ((a >> 8) & 255) + ((b >> 8) & 255) + ((d >> 8) & 255) + ((e >> 8) & 255);
			const u = (32768 * blue - 11059 * r - 21709 * g + 33685504) >> 18, v = (32768 * r - 27439 * g - 5329 * blue + 33685504) >> 18;
			colour[cb + c] = u > 255 ? 255 : u, colour[cr + c] = v > 255 ? 255 : v;
		}
	}
	if (clear === 0xff) return { colour };
	const alpha = new Uint8Array(colour.length).fill(128, size);
	for (let i = 0; i < size; i++) alpha[i] = p[i] >>> 24;
	return { colour, alpha };
}

/** One AV1 key frame of `i420`, as Chrome's encoder makes it. */
async function frame(i420: Uint8Array<ArrayBuffer>, w: number, h: number, quantizer: number) {
	let out: Uint8Array | undefined, bad: DOMException | undefined;
	const e = new VideoEncoder({ output: (c) => c.copyTo((out = new Uint8Array(c.byteLength))), error: (x) => (bad = x) });
	// Level 6.0, the most there is: what it really is stands in what comes out.
	e.configure({ codec: 'av01.0.16M.08', width: w, height: h, bitrateMode: 'quantizer', latencyMode: 'quality', framerate: 1 });
	const f = new VideoFrame(i420, { format: 'I420', codedWidth: w, codedHeight: h, timestamp: 0, colorSpace: { matrix: 'smpte170m', primaries: 'bt709', transfer: 'iec61966-2-1', fullRange: true } });
	try {
		e.encode(f, { keyFrame: true, av1: { quantizer } } as VideoEncoderEncodeOptions);
		await e.flush();
	} finally {
		f.close();
		if (e.state !== 'closed') e.close();
	}
	if (!out?.length) throw bad ?? new Error('no picture came out');
	return out[0] >> 3 === 2 ? out.subarray(2) : out;            // without the mark between frames of a film
}

/** Profile and level from a sequence header, as `av1C` has them. */
function config(obu: Uint8Array) {
	let at = 1;
	if (obu[0] & 4) at++;
	while (obu[at++] & 128);
	const bits = (from: number, n: number) => { let v = 0; for (let i = from; i < from + n; i++) v = v * 2 + ((obu[at + (i >> 3)] >> (7 - (i & 7))) & 1); return v; };
	const profile = bits(0, 3), still = bits(4, 1), level = still ? bits(5, 5) : bits(24, 5);
	if (obu[0] >> 3 !== 1 || (!still && bits(5, 1))) throw new Error('an AV1 stream unlike the ones Chrome makes');
	return [0x81, (profile << 5) | level, ((!still && level > 7 ? bits(29, 1) : 0) << 7) | 0x0c, 0];
}

export async function avif(image: ImageData): Promise<Blob> {
	const { width: w, height: h } = image, { colour, alpha } = planes(image.data, w, h);
	const items = await Promise.all([frame(colour, w, h, FINE), ...(alpha ? [frame(alpha, w, h, ALPHA)] : [])]), two = items.length > 1;
	const ftyp = box('ftyp', letters('avif'), u32(0), letters('avifmif1miafMA1B'));
	const meta = (from: number) => {
		let at = from;
		const places = items.map((d, i) => [...u16(i + 1), ...u16(0), ...u16(1), ...u32((at += d.length) - d.length), ...u32(d.length)]).flat();
		const size = full('ispe', 0, 0, u32(w), u32(h)), colr = box('colr', letters('nclx'), u16(1), u16(13), u16(6), [128]);
		return full('meta', 0, 0,
			full('hdlr', 0, 0, u32(0), letters('pict'), u32(0), u32(0), u32(0), [0]), full('pitm', 0, 0, u16(1)),
			full('iloc', 0, 0, [0x44, 0], u16(items.length), places),
			full('iinf', 0, 0, u16(items.length), ...items.map((_, i) => full('infe', 2, 0, u16(i + 1), u16(0), letters('av01'), [0]))),
			...(two ? [full('iref', 0, 0, box('auxl', u16(2), u16(1), u16(1)))] : []),
			box('iprp',
				box('ipco', size, full('pixi', 0, 0, [3, 8, 8, 8]), box('av1C', config(items[0])), colr, ...(two ? [box('av1C', config(items[1])), full('auxC', 0, 0, letters('urn:mpeg:mpegB:cicp:systems:auxiliary:alpha\0'))] : [])),
				full('ipma', 0, 0, u32(items.length), u16(1), [4, 1, 2, 0x83, 4], ...(two ? [[...u16(2), 4, 1, 2, 0x85, 6]] : []))));
	};
	const from = ftyp.length + meta(0).length + 8;
	return new Blob([ftyp, meta(from), new Uint8Array([...u32(items.reduce((n, d) => n + d.length, 8)), ...letters('mdat')]), ...items] as BlobPart[], { type: 'image/avif' });
}
