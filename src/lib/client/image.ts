// Pictures before they're sent: made small (AVIF, or JPEG where AVIF won't be shown), read for
// what they say about themselves (EXIF), and stripped of it without touching a pixel.

/** What a picture can be made small from: what the browser can draw that isn't moving. */
export const compressible = (type: string) => ['image/jpeg', 'image/png', 'image/webp', 'image/avif', 'image/bmp', 'image/heic', 'image/heif'].includes(type);

/** Photos sent in a message: at most this a side. */
export const PHOTO_SIDE = 2560;

export interface Encoded {
	data: ArrayBuffer;
	mimetype: string;
	width: number;
	height: number;
}

let worker: Worker | undefined;
let jobs = 0;
const waiting = new Map<number, { resolve: (b: ArrayBuffer) => void; reject: (e: Error) => void; timer: ReturnType<typeof setTimeout> }>();

/** A photo takes the encoder a second or two; on a phone short of memory it can die instead. */
const AVIF_TIMEOUT = 45_000;

/** The encoder died (a phone out of memory) or stopped answering: everything it had fails, and the next starts over. */
function encoderGone(why: string) {
	worker?.terminate();
	worker = undefined;
	for (const [id, job] of waiting) {
		clearTimeout(job.timer);
		waiting.delete(id);
		job.reject(new Error(why));
	}
}

/** AVIF from raw pixels, in a worker of its own. */
function avif(image: ImageData, quality: number): Promise<ArrayBuffer> {
	if (!worker) {
		worker = new Worker(new URL('./avif.worker.ts', import.meta.url), { type: 'module' });
		worker.onmessage = (e: MessageEvent<{ id: number; data?: ArrayBuffer; error?: string }>) => {
			const job = waiting.get(e.data.id);
			if (!job) return;
			waiting.delete(e.data.id);
			clearTimeout(job.timer);
			if (e.data.data) job.resolve(e.data.data);
			else job.reject(new Error(e.data.error ?? 'AVIF encoding failed'));
		};
		worker.onerror = (e) => {
			e.preventDefault();
			encoderGone(`The AVIF encoder failed: ${e.message || 'it stopped'}`);
		};
		worker.onmessageerror = () => encoderGone('The AVIF encoder failed');
	}
	const id = ++jobs;
	return new Promise((resolve, reject) => {
		const timer = setTimeout(() => encoderGone('The AVIF encoder took too long'), AVIF_TIMEOUT);
		waiting.set(id, { resolve, reject, timer });
		worker!.postMessage({ id, image, quality }, [image.data.buffer]);
	});
}

/**
 * The picture at most `maxSide` a side, upright, as AVIF (or JPEG), with none of its metadata:
 * only its pixels are drawn again.
 */
export async function encode(blob: Blob, opts: { maxSide: number; type?: 'avif' | 'jpeg'; quality?: number }): Promise<Encoded> {
	const bmp = await createImageBitmap(blob, { imageOrientation: 'from-image' });
	const scale = Math.min(1, opts.maxSide / Math.max(bmp.width, bmp.height));
	const width = Math.max(1, Math.round(bmp.width * scale));
	const height = Math.max(1, Math.round(bmp.height * scale));
	const canvas = new OffscreenCanvas(width, height);
	const ctx = canvas.getContext('2d')!;
	ctx.imageSmoothingQuality = 'high';
	ctx.drawImage(bmp, 0, 0, width, height);
	bmp.close();
	if (opts.type === 'jpeg') {
		const out = await canvas.convertToBlob({ type: 'image/jpeg', quality: opts.quality ?? 0.85 });
		return { data: await out.arrayBuffer(), mimetype: 'image/jpeg', width, height };
	}
	try {
		const data = await avif(ctx.getImageData(0, 0, width, height), opts.quality ?? 62);
		return { data, mimetype: 'image/avif', width, height };
	} catch (e) {
		// No AVIF (the encoder ran out of memory, as it can on a phone): JPEG, which the browser makes itself.
		console.warn('[image] AVIF failed, making a JPEG', e);
		const out = await canvas.convertToBlob({ type: 'image/jpeg', quality: 0.85 });
		return { data: await out.arrayBuffer(), mimetype: 'image/jpeg', width, height };
	}
}

/** A filename with another extension. */
export const renamed = (name: string, ext: string) => `${name.replace(/\.[^./]+$/, '') || 'photo'}.${ext}`;

// ---------------------------------------------------------------------------------------------
// Stripping metadata, losslessly: the file's own bytes, less the parts that are about it.
// ---------------------------------------------------------------------------------------------

/** Whether `strip` can take this file's metadata out without drawing it again. */
export const strippable = (type: string) => type === 'image/jpeg' || type === 'image/png' || type === 'image/webp';

/** The file without its EXIF, XMP, IPTC and text, or undefined for a kind it can't do. Colour profiles stay. */
export async function strip(file: Blob): Promise<Blob | undefined> {
	const bytes = new Uint8Array(await file.arrayBuffer());
	const out = file.type === 'image/jpeg' ? stripJpeg(bytes) : file.type === 'image/png' ? stripPng(bytes) : file.type === 'image/webp' ? stripWebp(bytes) : undefined;
	return out && new Blob([out as BlobPart], { type: file.type });
}

/** JPEG: every segment but APP1 (EXIF, XMP), APP13 (IPTC) and comments, until the image data. */
function stripJpeg(b: Uint8Array): Uint8Array | undefined {
	if (b[0] !== 0xff || b[1] !== 0xd8) return;
	const parts: Uint8Array[] = [b.subarray(0, 2)];
	let i = 2;
	while (i + 4 <= b.length) {
		if (b[i] !== 0xff) return;
		const marker = b[i + 1];
		// Start of scan: the rest is the picture.
		if (marker === 0xda) {
			parts.push(b.subarray(i));
			break;
		}
		const len = (b[i + 2] << 8) | b[i + 3];
		const drop = marker === 0xe1 || marker === 0xed || marker === 0xfe;
		if (!drop) parts.push(b.subarray(i, i + 2 + len));
		i += 2 + len;
	}
	return concat(parts);
}

/** PNG: every chunk but eXIf and text (tEXt, iTXt, zTXt, which hold XMP too) and the time. */
function stripPng(b: Uint8Array): Uint8Array | undefined {
	const sig = [137, 80, 78, 71, 13, 10, 26, 10];
	if (!sig.every((v, j) => b[j] === v)) return;
	const parts: Uint8Array[] = [b.subarray(0, 8)];
	let i = 8;
	while (i + 12 <= b.length) {
		const len = ((b[i] << 24) | (b[i + 1] << 16) | (b[i + 2] << 8) | b[i + 3]) >>> 0;
		const type = String.fromCharCode(b[i + 4], b[i + 5], b[i + 6], b[i + 7]);
		const end = i + 12 + len;
		if (!['eXIf', 'tEXt', 'iTXt', 'zTXt', 'tIME'].includes(type)) parts.push(b.subarray(i, end));
		i = end;
		if (type === 'IEND') break;
	}
	return concat(parts);
}

/** WebP: every chunk but EXIF and XMP, with the extended header's flags for them cleared. */
function stripWebp(b: Uint8Array): Uint8Array | undefined {
	const tag = (at: number) => String.fromCharCode(b[at], b[at + 1], b[at + 2], b[at + 3]);
	if (tag(0) !== 'RIFF' || tag(8) !== 'WEBP') return;
	const parts: Uint8Array[] = [];
	let i = 12;
	while (i + 8 <= b.length) {
		const len = b[i + 4] | (b[i + 5] << 8) | (b[i + 6] << 16) | (b[i + 7] << 24);
		const end = i + 8 + len + (len & 1);
		const t = tag(i);
		if (t === 'VP8X') {
			const chunk = b.slice(i, end);
			chunk[8] &= ~(0x08 | 0x04);
			parts.push(chunk);
		} else if (t !== 'EXIF' && t !== 'XMP ') parts.push(b.subarray(i, end));
		i = end;
	}
	const body = concat(parts);
	const head = new Uint8Array(12);
	head.set(b.subarray(0, 12));
	new DataView(head.buffer).setUint32(4, body.length + 4, true);
	return concat([head, body]);
}

function concat(parts: Uint8Array[]) {
	const out = new Uint8Array(parts.reduce((n, p) => n + p.length, 0));
	let at = 0;
	for (const p of parts) {
		out.set(p, at);
		at += p.length;
	}
	return out;
}

// ---------------------------------------------------------------------------------------------
// Reading what a picture says about itself.
// ---------------------------------------------------------------------------------------------

export interface Metadata {
	camera?: string;
	lens?: string;
	taken?: Date;
	exposure?: string;
	location?: { latitude: number; longitude: number };
	software?: string;
	/** Every tag, as it's written. */
	all: [string, string][];
}

/** What's in a picture's EXIF, GPS and XMP; nothing if it has none or can't be read. */
export async function metadata(file: Blob): Promise<Metadata> {
	const { default: exifr } = await import('exifr');
	const raw = (await exifr.parse(file, { tiff: true, exif: true, gps: true, xmp: true, iptc: true, icc: false, mergeOutput: true, translateValues: true }).catch(() => undefined)) as Record<string, unknown> | undefined;
	if (!raw) return { all: [] };
	const str = (v: unknown) => (v instanceof Date ? v.toLocaleString() : Array.isArray(v) ? v.join(', ') : v instanceof Uint8Array ? `${v.length} bytes` : typeof v === 'object' && v ? JSON.stringify(v) : String(v));
	const camera = [raw.Make, raw.Model].filter(Boolean).join(' ').replace(/^(\w+) \1 /i, '$1 ') || undefined;
	const exposure = [
		typeof raw.ExposureTime === 'number' ? (raw.ExposureTime >= 1 ? `${raw.ExposureTime} s` : `1/${Math.round(1 / raw.ExposureTime)} s`) : undefined,
		typeof raw.FNumber === 'number' ? `ƒ/${raw.FNumber}` : undefined,
		raw.ISO ? `ISO ${raw.ISO}` : undefined,
		// As a camera says it: the 35 mm equivalent (24 mm for an iPhone's main camera), not the sensor's own.
		typeof raw.FocalLengthIn35mmFormat === 'number' && raw.FocalLengthIn35mmFormat > 0 ? `${raw.FocalLengthIn35mmFormat} mm` : typeof raw.FocalLength === 'number' ? `${Math.round(raw.FocalLength)} mm` : undefined
	]
		.filter(Boolean)
		.join(' · ');
	const lat = raw.latitude, lon = raw.longitude;
	const model = typeof raw.Model === 'string' ? raw.Model : undefined;
	return {
		camera,
		lens: typeof raw.LensModel === 'string' ? lensName(raw.LensModel, model) : undefined,
		taken: (raw.DateTimeOriginal ?? raw.CreateDate) instanceof Date ? ((raw.DateTimeOriginal ?? raw.CreateDate) as Date) : undefined,
		exposure: exposure || undefined,
		location: typeof lat === 'number' && typeof lon === 'number' ? { latitude: lat, longitude: lon } : undefined,
		software: typeof raw.Software === 'string' ? softwareName(raw.Software, raw.Make, model) : undefined,
		all: Object.entries(raw)
			.filter(([k, v]) => v !== undefined && v !== null && k !== 'latitude' && k !== 'longitude')
			.map(([k, v]) => [k, str(v).slice(0, 200)])
	};
}

/**
 * A lens as it reads beside the camera and Exposure: without what they say already (the camera's
 * name, the focal length and aperture). "iPhone 17 Pro back triple camera 6.86mm f/1.78" is "Back
 * triple camera".
 */
function lensName(lens: string, model?: string): string {
	let s = model && lens.toLowerCase().startsWith(model.toLowerCase() + ' ') ? lens.slice(model.length + 1) : lens;
	// A loose focal length and aperture are Exposure's to say (a mounted lens's "24-70mm f/2.8L" is
	// its name, and stays).
	s = s.replace(/\s+\d+(?:\.\d+)?\s?mm(?=\s|$)/g, '').replace(/\s+[fƒ]\/\d+(?:\.\d+)?(?=\s|$)/g, '').trim();
	return s ? s.charAt(0).toUpperCase() + s.slice(1) : lens;
}

/** What made the file: a bare version from a phone's camera ("27.2") is its system's, named. */
function softwareName(software: string, make?: unknown, model?: string): string {
	if (!/^\d+(\.\d+)*$/.test(software.trim()) || make !== 'Apple') return software;
	const system = model?.startsWith('iPad') ? 'iPadOS' : model?.startsWith('iPhone') ? 'iOS' : undefined;
	return system ? `${system} ${software.trim()}` : software;
}

/** A profile picture, a banner or a chat's picture, made small as AVIF; a moving one stays as it is. */
export async function forProfile(file: File, maxSide: number): Promise<{ data: ArrayBuffer; mimetype: string }> {
	if (!compressible(file.type)) return { data: await file.arrayBuffer(), mimetype: file.type };
	const small = await encode(file, { maxSide }).catch(() => undefined);
	return small ?? { data: await file.arrayBuffer(), mimetype: file.type };
}

/** How big each is made: a picture shows at most this large (a profile opened full size), a banner across a wide card. */
export const AVATAR_SIDE = 800;
export const BANNER_SIDE = 1600;
