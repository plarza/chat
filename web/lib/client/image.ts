// Pictures made small before they're sent: AVIF, or JPEG where AVIF won't be shown. What they say about themselves is photo.ts's.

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

/** A profile picture, a banner or a chat's picture, made small as AVIF; a moving one stays as it is. */
export async function forProfile(file: File, maxSide: number): Promise<{ data: ArrayBuffer; mimetype: string }> {
	if (!compressible(file.type)) return { data: await file.arrayBuffer(), mimetype: file.type };
	const small = await encode(file, { maxSide }).catch(() => undefined);
	return small ?? { data: await file.arrayBuffer(), mimetype: file.type };
}

/** How big each is made: a picture shows at most this large (a profile opened full size), a banner across a wide card. */
export const AVATAR_SIDE = 800;
export const BANNER_SIDE = 1600;
