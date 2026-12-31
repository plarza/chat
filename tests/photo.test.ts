// What a picture says about itself, and the picture without it.
import { expect, test } from 'bun:test';
import { says, strip, tags } from '#lib/client/photo.ts';

type Tag = [tag: number, type: number, value: number[] | string];
/** A TIFF of these directories, in either order of bytes. */
function tiff(little: boolean, root: Tag[], exif: Tag[], gps: Tag[]) {
	const b = new Uint8Array(4096), v = new DataView(b.buffer), size = [0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8];
	let free = 1024;
	const directory = (at: number, all: Tag[]) => {
		v.setUint16(at, all.length, little);
		all.forEach(([tag, type, value], i) => {
			const e = at + 2 + i * 12, list = typeof value === 'string' ? [...new TextEncoder().encode(value + '\0')] : value, count = type === 5 ? list.length / 2 : list.length, bytes = count * size[type];
			v.setUint16(e, tag, little), v.setUint16(e + 2, type, little), v.setUint32(e + 4, count, little);
			let p = e + 8;
			if (bytes > 4) v.setUint32(p, free, little), p = free, free += (bytes + 1) & ~1;
			for (const n of list) type === 3 ? v.setUint16(p, n, little) : type === 4 || type === 5 ? v.setUint32(p, n, little) : v.setUint8(p, n), p += type === 5 ? 4 : size[type];
		});
	};
	b.set([...(little ? 'II' : 'MM')].map((c) => c.charCodeAt(0))), v.setUint16(2, 42, little), v.setUint32(4, 8, little);
	directory(8, [...root, [0x8769, 4, [256]], [0x8825, 4, [512]]]), directory(256, exif), directory(512, gps);
	return b.slice(0, free);
}
const phone = (little: boolean, turned = 6) => tiff(little,
	[[0x10f, 2, 'Apple'], [0x110, 2, 'iPhone 17 Pro'], [0x112, 3, [turned]], [0x131, 2, '27.2']],
	[[0x829a, 5, [1, 120]], [0x829d, 5, [178, 100]], [0x8827, 3, [64]], [0x9003, 2, '2026:12:24 18:30:05'], [0x927c, 7, Array(64).fill(7)], [0xa405, 3, [24]], [0xa434, 2, 'iPhone 17 Pro back triple camera 6.86mm f/1.78']],
	[[1, 2, 'S'], [2, 5, [33, 1, 52, 1, 768, 100]], [3, 2, 'E'], [4, 5, [151, 1, 12, 1, 3348, 100]]]);
const ascii = (s: string) => [...s].map((c) => c.charCodeAt(0)), part = (kind: number, b: number[] | Uint8Array) => [0xff, kind, (b.length + 2) >> 8, (b.length + 2) & 255, ...b];
const PIXELS = [...part(0xdb, Array(65).fill(1)), ...part(0xda, [1, 1, 0, 0, 63, 0]), 1, 2, 0xff, 0, 0xd9, 3, 0xff, 0xd0, 4, 0xff, 0xd9];
const jpeg = (...before: number[][]) => [0xff, 0xd8, ...before.flat(), ...PIXELS], exif = (b: Uint8Array) => part(0xe1, [...ascii('Exif\0\0'), ...b]), file = (b: number[], type = 'image/jpeg') => new Blob([new Uint8Array(b)], { type }), whole = async (b: Blob) => [...new Uint8Array(await b.arrayBuffer())];

for (const little of [true, false]) test(`a phone's photo says what it is (${little ? 'II' : 'MM'})`, async () => {
	const s = await says(file(jpeg(exif(phone(little))))), f = Object.fromEntries(s.facts);
	expect(f).toMatchObject({ Camera: 'Apple iPhone 17 Pro', Lens: 'Back triple camera', Exposure: '1/120 s · ƒ/1.78 · ISO 64 · 24 mm', Location: '33.86880° S, 151.20930° E', Software: 'iOS 27.2' });
	expect(f.Taken).toContain('30');
	expect(s.latitude).toBeCloseTo(-33.8688, 6), expect(s.longitude).toBeCloseTo(151.2093, 6);
	expect(Object.fromEntries(s.all)).toMatchObject({ 'TIFF Orientation': 'Turned right', 'Exif FNumber': 'ƒ/1.78', 'GPS LatitudeRef': 'S' });
	expect(s.all.some(([k]) => k.includes('Maker'))).toBe(false);
});
test('XMP and IPTC are read too, and what is said twice is said once', async () => {
	const xmp = '<x:xmpmeta xmlns:x="adobe:ns:meta/"><rdf:RDF><rdf:Description xmp:CreatorTool="Darkroom &amp; Co" tiff:Make="Apple"><dc:subject><rdf:Bag><rdf:li>sea</rdf:li><rdf:li>sky</rdf:li></rdf:Bag></dc:subject></rdf:Description></rdf:RDF></x:xmpmeta>';
	const iptc = [...ascii('Photoshop 3.0\0'), ...ascii('8BIM'), 4, 4, 0, 0, 0, 0, 0, 11, 0x1c, 2, 0x5a, 0, 6, ...ascii('Sydney'), 0];
	const t = await tags(file(jpeg(exif(phone(true)), part(0xe1, ascii(`http://ns.adobe.com/xap/1.0/\0${xmp}`)), part(0xed, iptc))));
	expect(t.get('XMP CreatorTool')).toBe('Darkroom & Co'), expect(t.get('XMP subject')).toBe('sea, sky'), expect(t.get('IPTC City')).toBe('Sydney'), expect(t.has('XMP Make')).toBe(false);
});
test('a JPEG without it keeps its pixels and which way up it is, and nothing that lies behind it', async () => {
	const hidden = jpeg(exif(phone(true))), out = await strip(file([...jpeg(exif(phone(false, 6)), part(0xfe, ascii('by me'))), ...hidden, ...ascii('ftypmp42 a film')]));
	const b = await whole(out!);
	expect(b.slice(-PIXELS.length)).toEqual(PIXELS);
	expect([...(await tags(out!))]).toEqual([['TIFF Orientation', 6]]);
	expect(new TextDecoder('latin1').decode(new Uint8Array(b))).not.toMatch(/Apple|by me|ftyp/);
	expect(await whole((await strip(file(jpeg(exif(phone(true, 1))))))!)).toEqual(jpeg());
});
test("a JPEG's brighter copy for HDR stays where its table says", async () => {
	const gain = jpeg(part(0xe1, ascii('http://ns.adobe.com/xap/1.0/\0<rdf:Description hdrgm:Version="1.0"/>'))), entry = (tag: number, type: number, count: number, v: number) => [tag >> 8, tag & 255, 0, type, 0, 0, 0, count, 0, 0, v >> 8, v & 255];
	const mpf = (a: number, b: number, at: number) => part(0xe2, [...ascii('MPF\0MM\0*'), 0, 0, 0, 8, 0, 2, ...entry(0xb001, 4, 1, 2), ...entry(0xb002, 7, 32, 38), 0, 0, 0, 0, 0, 3, 0, 0, 0, 0, a >> 8, a & 255, ...Array(8).fill(0), 0, 0, 0, 0, 0, 0, b >> 8, b & 255, 0, 0, at >> 8, at & 255, 0, 0, 0, 0]);
	const b = await whole((await strip(file([...jpeg(exif(phone(true, 1)), mpf(1, 1, 1)), ...gain])))!), v = new DataView(new Uint8Array(b).buffer), table = b.findIndex((_, i) => String.fromCharCode(...b.slice(i, i + 4)) === 'MPF\0') + 4;
	const at = table + v.getUint32(table + 38 + 24);
	expect(b.slice(at)).toEqual(gain), expect(v.getUint32(table + 38 + 20)).toBe(gain.length), expect(v.getUint32(table + 38 + 4)).toBe(at);
});
test('PNG, WebP and AVIF', async () => {
	const n32 = (n: number, little = false) => { const b = [n >>> 24, (n >> 16) & 255, (n >> 8) & 255, n & 255]; return little ? b.reverse() : b; }, chunk = (is: string, b: number[]) => [...n32(b.length), ...ascii(is), ...b, 0, 0, 0, 0];
	const head = chunk('IHDR', Array(13).fill(1)), body = chunk('IDAT', [1, 2, 3]), end = chunk('IEND', []), sign = [0x89, ...ascii('PNG\r\n\x1a\n')];
	const png = file([...sign, ...head, ...chunk('eXIf', [...phone(false, 1)]), ...chunk('tEXt', ascii('Software\0Paint')), ...body, ...end, ...ascii('more')], 'image/png');
	expect(Object.fromEntries((await says(png)).all)['PNG Software']).toBe('Paint'), expect(await whole((await strip(png))!)).toEqual([...sign, ...head, ...body, ...end]);
	const riff = (is: string, b: number[]) => [...ascii(is), ...n32(b.length, true), ...b, ...(b.length & 1 ? [0] : [])], all = [...ascii('WEBP'), ...riff('VP8X', [8, 0, 0, 0, 1, 0, 0, 1, 0, 0]), ...riff('VP8 ', [1, 2, 3]), ...riff('EXIF', [...phone(true, 1)])];
	const webp = file([...ascii('RIFF'), ...n32(all.length, true), ...all], 'image/webp'), bare = [...ascii('WEBP'), ...riff('VP8X', [0, 0, 0, 0, 1, 0, 0, 1, 0, 0]), ...riff('VP8 ', [1, 2, 3])];
	expect((await says(webp)).latitude).toBeCloseTo(-33.8688, 6), expect(await whole((await strip(webp))!)).toEqual([...ascii('RIFF'), ...n32(bare.length, true), ...bare]);
	// A thing of an AVIF, by its tables: one of EXIF, in the file's data.
	const t = [0, 0, 0, 0, ...phone(true, 1)], box = (is: string, b: number[]) => [...n32(b.length + 8), ...ascii(is), ...b], ftyp = box('ftyp', ascii('avif\0\0\0\0'));
	const meta = (at: number) => box('meta', [0, 0, 0, 0, ...box('iinf', [0, 0, 0, 0, 0, 1, ...box('infe', [2, 0, 0, 0, 0, 7, 0, 0, ...ascii('Exif'), 0])]), ...box('iloc', [0, 0, 0, 0, 0x44, 0, 0, 1, 0, 7, 0, 0, 0, 1, ...n32(at), ...n32(t.length)])]);
	const from = ftyp.length + meta(0).length + 8, avif = file([...ftyp, ...meta(from), ...box('mdat', [...t, 9, 9])], 'image/avif'), out = (await strip(avif))!;
	expect((await says(avif)).facts[0]).toEqual(['Camera', 'Apple iPhone 17 Pro']), expect(out.size).toBe(avif.size), expect((await whole(out)).slice(-2)).toEqual([9, 9]), expect((await tags(out)).size).toBe(0);
});
