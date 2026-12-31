// What a picture says about itself (EXIF, GPS, XMP, IPTC, a PNG's words), read from its head alone, and the same picture without it: its own bytes, less what is about it.
// JPEG, PNG, WebP, HEIC, AVIF, JPEG XL and TIFF. Nothing in a file can make it read outside of it, or for long: every number is looked up through `Bytes`, which has
// nothing but zeros beyond its end, and every walk goes forwards.

import { bytes, Bytes, MOST, reads, type Read } from './bytes.ts';
const words = (b: Uint8Array) => { try { return new TextDecoder('utf-8', { fatal: true }).decode(b); } catch { return new TextDecoder('latin1').decode(b); } };

// ---- where it lies in each kind of file

type Kind = 'exif' | 'xmp' | 'iptc' | 'text' | 'deflated' | 'time' | 'more';
/** A part of the file that is about the picture: `from` to `to` is the whole of it, `at` where its words begin, `size` how many. */
interface Part { kind: Kind; from: number; to: number; at: number; size: number; name?: string }
type Shape = 'jpeg' | 'png' | 'webp' | 'heif' | 'jxl' | 'tiff';

const XMP = 'http://ns.adobe.com/xap/1.0/\0';
async function* jpeg(b: Blob, read: Read): AsyncGenerator<Part> {
	for (let at = 2; at + 4 <= b.size; ) {
		const h = await read(at, 40);
		if (h.u8(0) !== 0xff) return;
		if (h.u8(1) === 0xff) { at++; continue; }                  // filling
		const kind = h.u8(1), size = h.u16(2), to = at + 2 + size;
		if (kind === 0xda || kind === 0xd9 || size < 2) return;
		const is = (what: string) => h.name(4, what.length) === what, says = (k: Kind, skip: number): Part => ({ kind: k, from: at, to, at: at + 4 + skip, size: size - 2 - skip });
		if (kind === 0xe1) yield is('Exif\0') ? says('exif', 6) : is(XMP) ? says('xmp', XMP.length) : says('more', 0);
		else if (kind === 0xed) yield says('iptc', 0);
		else if (kind === 0xfe) yield { ...says('text', 0), name: 'Comment' };
		at = to;
	}
}
async function* png(b: Blob, read: Read): AsyncGenerator<Part> {
	for (let at = 8; at + 12 <= b.size; ) {
		const h = await read(at, 96), size = h.u32(0), kind = h.name(4), to = at + 12 + size, part = (k: Kind, skip = 0, name?: string): Part => ({ kind: k, from: at, to, at: at + 8 + skip, size: Math.max(size - skip, 0), name });
		if (kind === 'IEND') return;
		if (kind === 'eXIf') yield part('exif');
		else if (kind === 'tIME') yield part('time');
		else if (kind === 'tEXt' || kind === 'zTXt' || kind === 'iTXt') {
			const end = h.all.indexOf(0, 8), name = words(h.part(8, Math.max(end - 8, 0)));
			if (end < 0) yield part('more');
			else if (kind !== 'iTXt') yield kind === 'tEXt' ? part('text', end - 7, name) : part('deflated', end - 6, name);
			else {                                                   // language and the name in it stand between
				const language = h.all.indexOf(0, end + 3), other = language < 0 ? -1 : h.all.indexOf(0, language + 1);
				yield other < 0 ? part('more') : part(h.u8(end + 1) ? 'deflated' : name === 'XML:com.adobe.xmp' ? 'xmp' : 'text', other - 7, name);
			}
		}
		at = to;
	}
}
async function* webp(b: Blob, read: Read): AsyncGenerator<Part> {
	for (let at = 12; at + 8 <= b.size; ) {
		const h = await read(at, 14), kind = h.name(0);
		h.little = true;
		const size = h.u32(4), to = at + 8 + size + (size & 1), skip = h.name(8, 6) === 'Exif\0\0' ? 6 : 0;
		if (kind === 'EXIF') yield { kind: 'exif', from: at, to, at: at + 8 + skip, size: size - skip };
		if (kind === 'XMP ') yield { kind: 'xmp', from: at, to, at: at + 8, size };
		at = to;
	}
}
/** HEIC, AVIF: things by number, what each is in `iinf` and where in `iloc`. */
async function* heif(b: Blob, read: Read): AsyncGenerator<Part> {
	for (let at = 0; at + 8 <= b.size; ) {
		const h = await read(at, 16), long = h.u32(0) === 1, size = long ? h.un(8, 8) : h.u32(0) || b.size - at;
		if (size < 8) return;
		if (h.name(4) !== 'meta') { at += size; continue; }
		const head = long ? 16 : 8, m = await read(at + head, Math.min(size - head, MOST)), are = new Map<number, Kind>();
		let idat = 0;
		const boxes = function* (from: number, to: number) { for (let i = from; i + 8 <= to; ) { const n = m.u32(i); if (n < 8) return; yield { kind: m.name(i + 4), at: i + 8, to: Math.min(i + n, to) }; i += n; } };
		for (const box of boxes(4, m.length)) {
			if (box.kind === 'idat') idat = at + head + box.at;
			if (box.kind === 'iinf') for (const e of boxes(box.at + (m.u8(box.at) ? 8 : 6), box.to)) {
				const wide = m.u8(e.at) >= 3 ? 4 : 2, kind = m.name(e.at + 4 + wide + 2), names = m.all.indexOf(0, e.at + 10 + wide);
				if (kind === 'Exif') are.set(m.un(e.at + 4, wide), 'exif');
				else if (kind === 'mime' && names > 0 && m.name(names + 1, 19) === 'application/rdf+xml') are.set(m.un(e.at + 4, wide), 'xmp');
			}
		}
		for (const box of boxes(4, m.length)) {
			if (box.kind !== 'iloc') continue;
			const v = m.u8(box.at), sizes = m.u16(box.at + 4), [offset, length, base, index] = [sizes >> 12, (sizes >> 8) & 15, (sizes >> 4) & 15, v ? sizes & 15 : 0], wide = v === 2 ? 4 : 2;
			let i = box.at + 6 + wide;
			for (let left = m.un(box.at + 6, wide); left-- > 0 && i < box.to; ) {
				const kind = are.get(m.un(i, wide)), inside = v ? m.u16(i + wide) & 15 : 0;
				i += wide + (v ? 2 : 0) + 2;
				const from = m.un(i, base), count = m.u16(i + base);
				i += base + 2;
				for (let k = 0; k < count && i < box.to; k++, i += index + offset + length) {
					const start = (inside ? idat : 0) + from + m.un(i + index, offset), size = m.un(i + index + offset, length);
					if (kind && inside < 2 && size && start + size <= b.size) yield { kind, from: start, to: start + size, at: start, size };
				}
			}
		}
		return;
	}
}
async function* jxl(b: Blob, read: Read): AsyncGenerator<Part> {
	for (let at = 0; at + 8 <= b.size; ) {
		const h = await read(at, 16), size = h.u32(0) || b.size - at, kind = h.name(4);
		if (size < 8) return;
		if (kind === 'Exif' || kind === 'xml ') yield { kind: kind === 'Exif' ? 'exif' : 'xmp', from: at, to: at + size, at: at + 8, size: size - 8 };
		at += size;
	}
}
async function shape(read: Read): Promise<Shape | undefined> {
	const h = await read(0, 16);
	if (h.u16(0) === 0xffd8) return 'jpeg';
	if (h.name(0) === '\x89PNG') return 'png';
	if (h.name(0) === 'RIFF' && h.name(8) === 'WEBP') return 'webp';
	if (h.name(4) === 'ftyp') return 'heif';
	if (h.name(4, 3) === 'JXL') return 'jxl';
	if (h.name(0) === 'II*\0' || h.name(0) === 'MM\0*') return 'tiff';
}
const parts = { jpeg, png, webp, heif, jxl, tiff: async function* (b: Blob, _: Read): AsyncGenerator<Part> { yield { kind: 'exif', from: 0, to: 0, at: 0, size: b.size }; } };

// ---- what is written there

type Value = string | number | number[];
const names = (all: string) => new Map(all.trim().split(/\s+/).map((s) => { const i = s.indexOf(':'); return [parseInt(s.slice(0, i), 16), s.slice(i + 1)] as const; }));
const TIFF = names('10e:ImageDescription 10f:Make 110:Model 112:Orientation 11a:XResolution 11b:YResolution 128:ResolutionUnit 131:Software 132:DateTime 13b:Artist 13c:HostComputer 4746:Rating 8298:Copyright 9c9b:XPTitle 9c9c:XPComment 9c9d:XPAuthor 9c9e:XPKeywords 9c9f:XPSubject');
const EXIF = names(`829a:ExposureTime 829d:FNumber 8822:ExposureProgram 8824:SpectralSensitivity 8827:ISO 8830:SensitivityType 8831:StandardOutputSensitivity 8832:RecommendedExposureIndex 9000:ExifVersion 9003:DateTimeOriginal 9004:DateTimeDigitized
	9010:OffsetTime 9011:OffsetTimeOriginal 9012:OffsetTimeDigitized 9102:CompressedBitsPerPixel 9201:ShutterSpeedValue 9202:ApertureValue 9203:BrightnessValue 9204:ExposureCompensation 9205:MaxApertureValue 9206:SubjectDistance 9207:MeteringMode 9208:LightSource
	9209:Flash 920a:FocalLength 9214:SubjectArea 9286:UserComment 9290:SubsecTime 9291:SubsecTimeOriginal 9292:SubsecTimeDigitized 9400:AmbientTemperature 9401:Humidity 9402:Pressure 9403:WaterDepth a000:FlashpixVersion a001:ColorSpace a002:PixelXDimension a003:PixelYDimension
	a20e:FocalPlaneXResolution a20f:FocalPlaneYResolution a210:FocalPlaneResolutionUnit a214:SubjectLocation a215:ExposureIndex a217:SensingMethod a300:FileSource a301:SceneType a401:CustomRendered a402:ExposureMode a403:WhiteBalance a404:DigitalZoomRatio
	a405:FocalLengthIn35mmFormat a406:SceneCaptureType a407:GainControl a408:Contrast a409:Saturation a40a:Sharpness a40c:SubjectDistanceRange a420:ImageUniqueID a430:CameraOwnerName a431:BodySerialNumber a432:LensSpecification a433:LensMake a434:LensModel a435:LensSerialNumber a436:ImageTitle a437:Photographer a438:ImageEditor a43a:CameraFirmware a460:CompositeImage a461:CompositeImageCount`);
const GPS = names('0:VersionID 1:LatitudeRef 2:Latitude 3:LongitudeRef 4:Longitude 5:AltitudeRef 6:Altitude 7:TimeStamp 8:Satellites 9:Status a:MeasureMode b:DOP c:SpeedRef d:Speed e:TrackRef f:Track 10:ImgDirectionRef 11:ImgDirection 12:MapDatum 13:DestLatitudeRef 14:DestLatitude 15:DestLongitudeRef 16:DestLongitude 17:DestBearingRef 18:DestBearing 19:DestDistanceRef 1a:DestDistance 1b:ProcessingMethod 1c:AreaInformation 1d:DateStamp 1e:Differential 1f:HPositioningError');
const IPTC = names('5:Title 7:EditStatus f:Category 14:SupplementalCategories 19:Keywords 28:Instructions 37:DateCreated 3c:TimeCreated 50:Byline 55:BylineTitle 5a:City 5c:Sublocation 5f:State 64:CountryCode 65:Country 69:Headline 6e:Credit 73:Source 74:Copyright 76:Contact 78:Caption 7a:Writer');
/** What a number stands for, from 0 on. */
const MEANS: Record<string, string[]> = Object.fromEntries(Object.entries({
	Orientation: ',Upright,Mirrored,Upside down,Upside down and mirrored,Mirrored and turned left,Turned right,Mirrored and turned right,Turned left', ResolutionUnit: ',,inches,centimetres',
	ExposureProgram: ',Manual,Automatic,Aperture priority,Shutter priority,Creative,Action,Portrait,Landscape,Bulb', MeteringMode: ',Average,Centre-weighted,Spot,Multi-spot,Pattern,Partial',
	LightSource: ',Daylight,Fluorescent,Tungsten,Flash,,,,,Fine weather,Cloudy,Shade,Daylight fluorescent,Day white fluorescent,Cool white fluorescent,White fluorescent', SensingMethod: ',,One-chip colour area,Two-chip colour area,Three-chip colour area,Colour sequential area,,Trilinear,Colour sequential linear',
	FileSource: ',,,Digital camera', SceneType: ',Photographed', CustomRendered: 'Normal,Custom', ExposureMode: 'Automatic,Manual,Bracketed', WhiteBalance: 'Automatic,Manual', SceneCaptureType: 'Standard,Landscape,Portrait,Night', GainControl: 'None,Low gain up,High gain up,Low gain down,High gain down',
	Contrast: 'Normal,Soft,Hard', Saturation: 'Normal,Low,High', Sharpness: 'Normal,Soft,Hard', SubjectDistanceRange: ',Macro,Close,Distant', CompositeImage: ',Not a composite,Composite,Composite made while shooting', AltitudeRef: 'Above sea level,Below sea level', FocalPlaneResolutionUnit: ',,inches,centimetres'
}).map(([k, v]) => [k, v.split(',')]));
const SIZES = [0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8, 4];

/** A TIFF's directories into `to`, as `TIFF Make`, `Exif FNumber`, `GPS Latitude`. */
function tiff(all: Uint8Array<ArrayBuffer>, to: Map<string, Value>) {
	const t = new Bytes(all, all[0] === 0x49);
	if (t.u16(2) !== 42 && t.u16(2) !== 0x4f52 && t.u16(2) !== 0x55) return;
	const directory = (at: number, group: string, known: Map<number, string>) => {
		const inside: Record<number, number> = {};
		for (let i = 0, n = Math.min(t.u16(at), 512); i < n; i++) {
			const e = at + 2 + i * 12, tag = t.u16(e), type = t.u16(e + 2), count = t.u32(e + 4), size = SIZES[type] ?? 0, from = count * size > 4 ? t.u32(e + 8) : e + 8, name = known.get(tag);
			if (tag === 0x8769 || tag === 0x8825) inside[tag] = t.u32(e + 8);
			if (!name || !size || !count || count * size > MOST || !t.in(from, count * size)) continue;
			const v = value(t, name, type, count, from, size);
			if (v !== undefined && v !== '') to.set(`${group} ${name}`, v);
		}
		return inside;
	};
	const inside = directory(t.u32(4), 'TIFF', TIFF);
	if (inside[0x8769]) directory(inside[0x8769], 'Exif', EXIF);
	if (inside[0x8825]) directory(inside[0x8825], 'GPS', GPS);
}
function value(t: Bytes, name: string, type: number, count: number, at: number, size: number): Value | undefined {
	const raw = t.part(at, count * size), text = (b: Uint8Array) => words(b).replace(/\0[\s\S]*$/, '').trim();
	if (type === 2) return text(raw);
	if (name.startsWith('XP')) return new TextDecoder('utf-16le').decode(raw).replace(/\0[\s\S]*$/, '').trim();
	if (name === 'UserComment' || name === 'ProcessingMethod' || name === 'AreaInformation') {
		const how = t.name(at, 8);
		return (how.startsWith('UNICODE') ? new TextDecoder(t.little ? 'utf-16le' : 'utf-16be').decode(raw.subarray(8)).replace(/\0+$/, '') : text(raw.subarray(8))).trim();
	}
	if (name.endsWith('Version')) return text(raw).replace(/^0?(\d)(\d)(\d)0?$/, '$1.$2$3').replace(/^0?(\d)\.(\d)0$/, '$1.$2');
	if (type === 7 && count > 4) return undefined;               // the maker's own: nobody can read it
	const one = (i: number) => {
		const p = at + i * size, v = t.view, l = t.little;
		switch (type) {
			case 3: return t.u16(p);
			case 4: case 13: return t.u32(p);
			case 5: return t.u32(p) / t.u32(p + 4);
			case 6: return v.getInt8(p);
			case 8: return v.getInt16(p, l);
			case 9: return v.getInt32(p, l);
			case 10: return v.getInt32(p, l) / v.getInt32(p + 4, l);
			case 11: return v.getFloat32(p, l);
			case 12: return v.getFloat64(p, l);
			default: return t.u8(p);
		}
	};
	const all = Array.from({ length: Math.min(count, 64) }, (_, i) => one(i)).filter(Number.isFinite);
	return all.length > 1 ? all : all[0];
}

const ENTITIES: Record<string, string> = { amp: '&', lt: '<', gt: '>', quot: '"', apos: "'" };
const unescaped = (s: string) => s.replace(/&(?:#x([\da-f]{1,6})|#(\d{1,7})|(\w+));/gi, (all, hex, dec, name) => { const n = hex ? parseInt(hex, 16) : Number(dec); return name ? (ENTITIES[name] ?? all) : n <= 0x10ffff ? String.fromCodePoint(n) : all; });
/** XMP: each property that stands right in a description, by its name, and the words in it, however deep. */
function xmp(text: string, to: Map<string, Value>) {
	const open: string[] = [], said: string[] = [];
	const says = (name: string, v: string) => {
		const s = unescaped(v).trim(), key = `XMP ${name.slice(name.indexOf(':') + 1)}`;
		if (s && !/^(xmlns|rdf|xml)\b/.test(name) && !/^(xmpMM|xmpNote|stEvt|stRef|GContainer|Container|Item|hdrgm)\b/.test(name) && !to.has(key)) to.set(key, s);
	};
	for (const [, closes, name, attributes, empty, words] of text.matchAll(/<(\/?)([\w:.-]+)((?:"[^"]*"|'[^']*'|[^"'>])*?)(\/?)>|([^<]+)/g)) {
		if (words !== undefined) { if (open.length > 1 && words.trim()) said.push(words.trim()); continue; }
		const inside = open.at(-1);
		if (closes) {
			if (open.lastIndexOf(name) < 0) continue;
			open.length = open.lastIndexOf(name);
			if (open.at(-1) === 'rdf:Description' && !open.slice(0, -1).includes('rdf:Description')) says(name, said.join(', ')), said.length = 0;
			continue;
		}
		if (name === 'rdf:Description' && inside === 'rdf:RDF') { said.length = 0; for (const [, k, a, b] of attributes.matchAll(/([\w:.-]+)\s*=\s*(?:"([^"]*)"|'([^']*)')/g)) says(k, a ?? b); }
		if (!empty && !name.startsWith('?')) open.push(name);
	}
}
/** Photoshop's: among its resources number 0x404 is IPTC, a list of a set, a number and words. */
function iptc(b: Bytes, to: Map<string, Value>) {
	const start = b.name(0, 14) === 'Photoshop 3.0\0' ? 14 : b.length;
	for (let at = start; b.name(at) === '8BIM'; ) {
		const kind = b.u16(at + 4), name = (b.u8(at + 6) + 2) & ~1, size = b.u32(at + 6 + name), from = at + 10 + name;
		if (kind === 0x404) for (let i = from; b.u8(i) === 0x1c && i < from + size; ) {
			const n = b.u16(i + 3), is = b.u8(i + 1) === 2 ? IPTC.get(b.u8(i + 2)) : undefined;
			if (n & 0x8000) break;
			if (is) { const key = `IPTC ${is}`, had = to.get(key), s = words(b.part(i + 5, n)).trim(); if (s) to.set(key, had ? `${had}, ${s}` : s); }
			i += 5 + n;
		}
		at = from + size + (size & 1);
	}
}

async function inflated(b: Uint8Array<ArrayBuffer>) {
	const from = new Blob([b]).stream().pipeThrough(new DecompressionStream('deflate')).getReader(), got: Uint8Array<ArrayBuffer>[] = [];
	for (let n = 0; n < MOST; ) { const { value, done } = await from.read(); if (done) break; got.push(value), n += value.length; }
	void from.cancel().catch(() => {});
	return new Uint8Array(await new Blob(got).arrayBuffer());
}
/** Everything a picture says, by group and name, as it is written. */
export async function tags(file: Blob): Promise<Map<string, Value>> {
	const read = reads(file), to = new Map<string, Value>(), is = await shape(read), later: (() => void)[] = [];
	if (is) for await (const p of parts[is](file, read)) {
		if (p.kind === 'more' || p.kind === 'time' || (p.size > MOST && is !== 'tiff')) continue;
		let b = (await read(p.at, Math.min(p.size, MOST * 8))).all;
		if (p.kind === 'exif') {
			if (is === 'heif' || is === 'jxl') b = b.subarray(4 + new Bytes(b).u32(0));                     // how far its TIFF is
			tiff(b, to);
		} else if (p.kind === 'iptc') iptc(new Bytes(b), to);
		else {
			if (p.kind === 'deflated') b = await inflated(b).catch(() => new Uint8Array());
			const s = words(b), x = p.kind === 'xmp' || p.name === 'XML:com.adobe.xmp';
			if (x) later.push(() => xmp(s, to));
			else if (s.trim()) to.set(is === 'png' ? `PNG ${p.name}` : p.name ?? 'Comment', s.trim());
		}
	}
	later.forEach((f) => f());                                  // of two that say the same, EXIF does
	for (const [k, v] of to) if (k.startsWith('XMP ') && ['TIFF', 'Exif'].some((g) => String(to.get(`${g} ${k.slice(4)}`)) === v)) to.delete(k);
	return to;
}

const two = (n: number) => String(Math.round(n * 100) / 100);
function shown(key: string, v: Value): string {
	const name = key.slice(key.indexOf(' ') + 1);
	if (typeof v === 'string') return v;
	if (Array.isArray(v)) return name === 'TimeStamp' ? v.map((n) => String(Math.floor(n)).padStart(2, '0')).join(':') : name === 'VersionID' ? v.join('.') : name === 'Latitude' || name === 'Longitude' ? `${v[0]}° ${two(v[1] ?? 0)}′ ${two(v[2] ?? 0)}″` : v.map(two).join(', ');
	if (MEANS[name]?.[v]) return MEANS[name][v];
	if (name === 'ExposureTime') return v >= 1 ? `${two(v)} s` : v > 0 ? `1/${Math.round(1 / v)} s` : '0 s';
	if (name === 'FNumber') return `ƒ/${two(v)}`;
	if (name === 'FocalLength' || name === 'FocalLengthIn35mmFormat') return `${two(v)} mm`;
	if (name === 'Altitude' || name === 'HPositioningError' || name === 'SubjectDistance') return `${two(v)} m`;
	if (name === 'Flash') return v & 1 ? 'Fired' : 'Did not fire';
	if (name === 'ColorSpace') return v === 1 ? 'sRGB' : v === 0xffff ? 'Uncalibrated' : String(v);
	return String(Math.round(v * 1e4) / 1e4);
}

let clock: Intl.DateTimeFormat | undefined;                  // made once: it takes longer than all the rest
export interface Says { facts: [label: string, value: string][]; all: [name: string, value: string][]; latitude?: number; longitude?: number }
/** What is worth saying first of a picture, and all of it. */
export async function says(file: Blob): Promise<Says> {
	const t = await tags(file), out: Says = { facts: [], all: [...t].map(([k, v]) => [k, shown(k, v).replace(/\s+/g, ' ').slice(0, 256)]) };
	const get = (name: string) => t.get(`TIFF ${name}`) ?? t.get(`Exif ${name}`) ?? t.get(`XMP ${name}`);
	const text = (name: string) => { const v = get(name); return typeof v === 'string' ? v : undefined; }, number = (name: string) => { const v = get(name), n = Array.isArray(v) ? v[0] : v; return typeof n === 'number' ? n : undefined; };
	const say = (label: string, v?: string) => v && out.facts.push([label, v]);
	const make = text('Make'), model = text('Model'), lens = text('LensModel') ?? text('Lens'), time = number('ExposureTime'), f = number('FNumber'), iso = number('ISO'), film = number('FocalLengthIn35mmFormat'), own = number('FocalLength');
	say('Camera', !make ? model : !model ? make : model.toLowerCase().startsWith(make.toLowerCase()) ? model : `${make} ${model}`);
	say('Lens', lens && lensName(lens, model));
	// As a camera says it: what it would be on 35 mm film (24 mm for an iPhone's main camera), not the sensor's own.
	say('Exposure', [time && shown('Exif ExposureTime', time), f && `ƒ/${two(f)}`, iso && `ISO ${iso}`, film ? `${Math.round(film)} mm` : own && `${Math.round(own)} mm`].filter(Boolean).join(' · '));
	// The clock where it was taken, not here.
	const when = /^(\d{4})\D(\d\d)\D(\d\d)\D(\d\d):(\d\d)(?::(\d\d))?/.exec(text('DateTimeOriginal') ?? text('DateTimeDigitized') ?? text('DateCreated') ?? text('CreateDate') ?? '');
	if (when) { const [y, mo, d, h, mi] = when.slice(1).map(Number), at = new Date(y, mo - 1, d, h, mi); if (y && mo && mo <= 12 && d && d <= 31) say('Taken', (clock ??= new Intl.DateTimeFormat(undefined, { dateStyle: 'medium', timeStyle: 'short' })).format(at)); }
	const place = (name: string, below: string, most: number) => {
		const v = t.get(`GPS ${name}`), ref = t.get(`GPS ${name}Ref`), [d, m = 0, s = 0] = Array.isArray(v) ? v : typeof v === 'number' ? [v] : [NaN], n = d + m / 60 + s / 3600;
		return typeof ref === 'string' && n <= most ? (ref.toUpperCase() === below ? -n : n) : undefined;
	};
	const lat = place('Latitude', 'S', 90), lon = place('Longitude', 'W', 180);
	if (lat !== undefined && lon !== undefined && (lat || lon)) {   // 0, 0 is a camera that didn't know
		out.latitude = lat, out.longitude = lon;
		say('Location', `${Math.abs(lat).toFixed(5)}° ${lat < 0 ? 'S' : 'N'}, ${Math.abs(lon).toFixed(5)}° ${lon < 0 ? 'W' : 'E'}`);
	}
	const software = text('Software') ?? text('CreatorTool') ?? (t.get('PNG Software') as string | undefined);
	say('Software', software && softwareName(software, make, model));
	return out;
}

/** A lens beside the camera and the exposure, without what those say already: "iPhone 17 Pro back triple camera 6.86mm f/1.78" is "Back triple camera". A mounted lens's "24-70mm f/2.8L" is its name, and stays. */
function lensName(lens: string, model?: string): string {
	const s = (model && lens.toLowerCase().startsWith(model.toLowerCase() + ' ') ? lens.slice(model.length + 1) : lens).replace(/\s+\d+(?:\.\d+)?\s?mm(?=\s|$)/g, '').replace(/\s+[fƒ]\/\d+(?:\.\d+)?(?=\s|$)/g, '').trim();
	return s ? s.charAt(0).toUpperCase() + s.slice(1) : lens;
}
/** A bare version from a phone's camera ("27.2") is its system's, and named so. */
function softwareName(software: string, make?: string, model?: string): string {
	const system = make !== 'Apple' || !/^\d+(\.\d+)*$/.test(software.trim()) ? undefined : model?.startsWith('iPad') ? 'iPadOS' : model?.startsWith('iPhone') ? 'iOS' : undefined;
	return system ? `${system} ${software.trim()}` : software;
}

// ---- the picture without it

/** Whether `strip` can do this kind. */
export const strippable = (type: string) => ['image/jpeg', 'image/png', 'image/webp', 'image/avif', 'image/heic', 'image/heif'].includes(type);
/** EXIF that says which way up it is and nothing else. */
const upright = (turned: number) => new Uint8Array([0x4d, 0x4d, 0, 42, 0, 0, 0, 8, 0, 1, 1, 0x12, 0, 3, 0, 0, 0, 1, 0, turned, 0, 0, 0, 0, 0, 0]);
const ascii = (s: string) => Uint8Array.from(s, (c) => c.charCodeAt(0));
const framed = (n: number, at: 'big' | 'little' = 'big') => { const b = new Uint8Array(4); new DataView(b.buffer).setUint32(0, n, at === 'little'); return b; };
const crc = (all: Uint8Array) => { let c = ~0; for (const b of all) { c ^= b; for (let k = 0; k < 8; k++) c = c & 1 ? (c >>> 1) ^ 0xedb88320 : c >>> 1; } return ~c >>> 0; };

/** The file without what it says, every pixel as it was, or undefined where that can't be. Which way up it is, its colours and its brighter copy for HDR stay. */
export async function strip(file: Blob): Promise<Blob | undefined> {
	const read = reads(file), is = await shape(read);
	if (!is || is === 'tiff' || is === 'jxl') return;
	const about = await Array.fromAsync(parts[is](file, read)), turned = is === 'heif' ? 1 : Number((await tags(file)).get('TIFF Orientation') ?? 1), turn = turned > 1 && turned <= 8;
	let out: Blob | undefined;
	if (is === 'jpeg') out = await bare(file, turn ? turned : 0);
	else {
		const pieces: BlobPart[] = [];
		let at = 0;
		const keep = (to: number) => { if (to > at) pieces.push(file.slice(at, to)); };
		// A HEIC's things lie where its table says, so there they are blanked: nothing moves.
		for (const p of about) keep(p.from), at = p.to, is === 'heif' && pieces.push(p.kind === 'xmp' ? new Uint8Array(p.size).fill(32) : new Uint8Array(p.size));
		if (is === 'png') {
			const end = await iend(file);
			if (!end) return;
			keep(end), out = new Blob(pieces);
			if (turn) { const c = new Uint8Array([...ascii('eXIf'), ...upright(turned)]); out = new Blob([out.slice(0, 33), framed(c.length - 4), c, framed(crc(c)), out.slice(33)]); }   // after its head
		} else if (is === 'webp') {
			const size = (await bytes(file, 4, 4, true)).u32(0) + 8;
			keep(Math.min(size, file.size)), out = new Blob(pieces);
			const h = await bytes(out, 0, 21), body: BlobPart[] = [out.slice(12)];
			if (h.name(12) === 'VP8X') body.splice(0, 1, out.slice(12, 20), new Uint8Array([(h.u8(20) & ~0x0c) | (turn ? 8 : 0)]), out.slice(21));
			if (turn && h.name(12) === 'VP8X') body.push(ascii('EXIF'), framed(26, 'little'), upright(turned));
			const b = new Blob(body);
			out = new Blob([ascii('RIFF'), framed(b.size + 4, 'little'), ascii('WEBP'), b]);
		} else keep(file.size), out = new Blob(pieces);
	}
	// It isn't said to be rid of it before it was looked at again.
	return out && [...(await tags(out)).keys()].every((k) => k === 'TIFF Orientation') ? new Blob([out], { type: file.type }) : undefined;
}
async function iend(b: Blob) {
	const read = reads(b);
	for (let at = 8; at + 12 <= b.size; ) { const h = await read(at, 8), to = at + 12 + h.u32(0); if (h.name(4) === 'IEND') return to; at = to; }
}

const MPF = 'MPF\0', GAIN = /hdrgm:|HDRGainMap/, PERSONAL = /\b(?:exif|tiff|photoshop|xmpMM|dc|aux|Iptc4xmpCore):|xmp:(?:Create|Modify|Creator)/;
/** Where one JPEG ends: the first end that isn't inside a segment. */
function ends(b: Bytes, start: number) {
	for (let at = start + 2; at + 2 <= b.length; ) {
		if (b.u8(at) !== 0xff) { at = b.all.indexOf(0xff, at); if (at < 0) return 0; continue; }
		const kind = b.u8(at + 1);
		if (kind === 0xd9) return at + 2;
		at += kind === 0xff ? 1 : kind === 0 || (kind >= 0xd0 && kind <= 0xd8) || kind === 1 ? 2 : 2 + b.u16(at + 2);
	}
	return 0;
}
/** One JPEG of a file, without what is about it. `gain`: it is the brighter copy, whose XMP says how it is laid over the other. */
function picked(b: Bytes, from: number, to: number, turned: number, gain: boolean) {
	const all: Uint8Array<ArrayBuffer>[] = [b.part(from, 2) as Uint8Array<ArrayBuffer>], segment = (kind: number, data: Uint8Array) => new Uint8Array([0xff, kind, (data.length + 2) >> 8, (data.length + 2) & 255, ...data]);
	if (turned) all.push(segment(0xe1, new Uint8Array([...ascii('Exif\0\0'), ...upright(turned)])));
	let table = -1, at = from + 2, whole = 2 + (turned ? all[1].length : 0);
	while (at + 4 <= to && b.u8(at) === 0xff && b.u8(at + 1) !== 0xda) {
		if (b.u8(at + 1) === 0xff) { at++; continue; }
		const kind = b.u8(at + 1), n = 2 + b.u16(at + 2), data = b.part(at, n) as Uint8Array<ArrayBuffer>, xmp = gain && kind === 0xe1 && b.name(at + 4, XMP.length) === XMP ? words(data) : '';
		if ((kind !== 0xe1 && kind !== 0xed && kind !== 0xfe) || (GAIN.test(xmp) && !PERSONAL.test(xmp))) {
			if (kind === 0xe2 && b.name(at + 4) === MPF) table = whole + 8;
			all.push(data), whole += n;
		}
		at += n;
	}
	all.push(b.part(at, to - at) as Uint8Array<ArrayBuffer>);
	return { all, table, size: whole + to - at };
}
/** Whether its XMP says that the brighter copy is there. */
const laid = async (file: Blob) => { for await (const p of jpeg(file, reads(file))) if (p.kind === 'xmp' && (await file.slice(p.at, p.at + p.size).text()).includes('hdrgm:Version')) return true; return false; };
const layer = (size: number) => {
	const item = (is: string) => `<rdf:li rdf:parseType="Resource"><Container:Item Item:Mime="image/jpeg" ${is}/></rdf:li>`;
	const s = ascii(`${XMP}<x:xmpmeta xmlns:x="adobe:ns:meta/"><rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#"><rdf:Description xmlns:hdrgm="http://ns.adobe.com/hdr-gain-map/1.0/" xmlns:Container="http://ns.google.com/photos/1.0/container/" xmlns:Item="http://ns.google.com/photos/1.0/container/item/" hdrgm:Version="1.0"><Container:Directory><rdf:Seq>${item('Item:Semantic="Primary"')}${item(`Item:Semantic="GainMap" Item:Length="${size}"`)}</rdf:Seq></Container:Directory></rdf:Description></rdf:RDF></x:xmpmeta>`);
	return new Uint8Array([0xff, 0xe1, (s.length + 2) >> 8, (s.length + 2) & 255, ...s]);
};
async function bare(file: Blob, turned: number): Promise<Blob | undefined> {
	const b = new Bytes(new Uint8Array(await file.arrayBuffer())), end = ends(b, 0);
	if (!end) return;
	const first = picked(b, 0, end, turned, false);
	// The brighter copy lies behind, where the MPF table in the first one says. Whatever else is there (a film, a copy with a place in it) goes.
	let gain = -1;
	for (let at = b.all.indexOf(0xff, end); at >= 0 && gain < 0; at = b.all.indexOf(0xff, at + 1)) if (b.u8(at + 1) === 0xd8 && b.u8(at + 2) === 0xff) { const to = ends(b, at); if (to && GAIN.test(words(b.part(at, Math.min(to - at, 8192))))) gain = at; else if (to) at = to - 1; }
	const table = new Bytes(new Uint8Array(first.all.find((p) => p[1] === 0xe2 && String.fromCharCode(...p.subarray(4, 8)) === MPF) ?? []));
	const rest = first.all.filter((p) => !(p[1] === 0xe2 && String.fromCharCode(...p.subarray(4, 8)) === MPF));
	if (gain < 0 || !table.length) return new Blob(rest);
	const second = picked(b, gain, ends(b, gain), 0, true);
	if (await laid(file)) first.all.splice(1, 0, layer(second.size)), first.size += first.all[1].length, first.table += first.all[1].length;   // Android looks for it there
	const t = new Bytes(table.all.slice(8), table.u8(8) === 0x49), ifd = t.u32(4);
	for (let i = 0; i < Math.min(t.u16(ifd), 64); i++) {
		const e = ifd + 2 + i * 12;
		if (t.u16(e) === 0xb001) t.view.setUint32(e + 8, 2, t.little);
		if (t.u16(e) !== 0xb002) continue;
		const list = t.u32(e + 8);
		if (!t.in(list, 32)) return new Blob(rest);
		t.view.setUint32(e + 4, 32, t.little);
		t.view.setUint32(list + 4, first.size, t.little), t.view.setUint32(list + 20, second.size, t.little), t.view.setUint32(list + 24, first.size - first.table, t.little);
	}
	table.all.set(t.all, 8);
	return new Blob([...first.all.map((p) => (p[1] === 0xe2 && String.fromCharCode(...p.subarray(4, 8)) === MPF ? table.all : p)), ...second.all]);
}
