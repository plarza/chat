import type { MediaInfo } from '#lib/protocol.ts';
import { originalOnly, retainMedia } from './media.ts';

type Size = { width: number; height: number };
export type Picture = { source: string; opts: Size | { mimetype?: string } };

/** A supplied thumbnail is already reduced. Requesting another thumbnail of it can
 * fail on homeservers that don't decode AVIF. Always keep the other version as a fallback. */
export function pictures(m: MediaInfo, size: Size, video: boolean): Picture[] {
	const preview: Picture[] = m.thumbnail ? [{ source: m.thumbnail, opts: {} }] : [];
	if (video) return preview;
	const full = { source: m.source, opts: { mimetype: m.mimetype } };
	const scaled = { source: m.source, opts: size };
	const whole = m.animated || (m.size !== undefined && m.size < 200_000) || m.mimetype === 'image/svg+xml';
	if (originalOnly(m.source)) return whole ? [full, ...preview] : [...preview, full];
	if (whole) return [full, ...preview, scaled];
	return [...preview, scaled, full];
}

/** Try the AVIF software decoder only if the browser couldn't display the original.
 * Never change the bytes saved by Download. */
async function decodeAvif(blob: Blob): Promise<Blob> {
	const header = new TextDecoder().decode(await blob.slice(4, 32).arrayBuffer());
	if (!header.startsWith('ftyp') || !header.includes('avif')) throw new Error('Not an AVIF image');
	const worker = new Worker(new URL('./avif-decode.worker.ts', import.meta.url), { type: 'module' });
	let timer: ReturnType<typeof setTimeout> | undefined;
	try {
		return await new Promise<Blob>((resolve, reject) => {
			const fail = () => reject(new Error('Unable to decode AVIF'));
			timer = setTimeout(fail, 15_000);
			worker.onmessage = ({ data }) => data instanceof Blob ? resolve(data) : fail();
			worker.onerror = worker.onmessageerror = fail;
			worker.postMessage(blob);
		});
	} finally {
		clearTimeout(timer);
		worker.terminate();
	}
}

const decoded = new WeakMap<Blob, Promise<void>>();
const decoding = new WeakMap<Blob, Promise<Blob>>();

// A timeline and lightbox can fail the same native decode in one frame.
// Share the conversion without keeping the expanded PNG once it finishes.
function softwareDecode(blob: Blob) {
	let pending = decoding.get(blob);
	if (!pending) {
		pending = decodeAvif(blob).finally(() => decoding.delete(blob));
		decoding.set(blob, pending);
	}
	return pending;
}
export interface LoadedPicture { url: string; release(): void }

/** Verify a picture once per cached blob, including when the timeline and
 * lightbox open it at the same time. Keep software-decoded PNGs out of the LRU. */
export async function loadPicture(pic: Picture, reload = false): Promise<LoadedPicture> {
	const held = await retainMedia(pic.source, { ...pic.opts, reload });
	try {
		let check = decoded.get(held.blob);
		if (!check) {
			const img = new Image();
			img.src = held.url;
			check = img.decode();
			decoded.set(held.blob, check);
		}
		await check;
		return held;
	} catch {
		held.release();
		decoded.delete(held.blob);
		const url = URL.createObjectURL(await softwareDecode(held.blob));
		return { url, release: () => URL.revokeObjectURL(url) };
	}
}
