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

let worker: Worker | undefined, jobs = 0;
const waiting = new Map<number, { resolve(made: Encoded): void; reject(e: Error): void }>();

/**
 * The picture at most `maxSide` a side, upright, as AVIF (or JPEG), with none of its metadata: only its pixels are drawn again.
 */
export function encode(blob: Blob, { maxSide, type = 'avif' }: { maxSide: number; type?: 'avif' | 'jpeg' }): Promise<Encoded> {
	if (!worker) {
		const w = (worker = new Worker(new URL('./image.worker.ts', import.meta.url), { type: 'module' }));
		w.onmessage = ({ data: { id, made, error } }: MessageEvent<{ id: number; made?: Encoded; error?: string }>) => {
			const job = waiting.get(id);
			waiting.delete(id);
			made ? job?.resolve(made) : job?.reject(new Error(error));
		};
		// Out of memory, on a small device: what it had fails, and the next picture starts another.
		w.onerror = (e) => {
			e.preventDefault(), w.terminate(), (worker = undefined);
			for (const [id, job] of waiting) waiting.delete(id), job.reject(new Error(e.message || 'the picture took too much memory'));
		};
	}
	return new Promise((resolve, reject) => (waiting.set(++jobs, { resolve, reject }), worker!.postMessage({ id: jobs, blob, side: maxSide, type })));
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
