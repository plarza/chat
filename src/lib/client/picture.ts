import type { MediaInfo } from '#lib/protocol.ts';
import { mediaBlob } from './media.ts';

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

/** Each visible picture owns its URL until the next one is ready or the view closes.
 * A download alone isn't enough to establish that a browser can display the result. */
export async function loadPicture(pic: Picture): Promise<string> {
	const blob = await mediaBlob(pic.source, pic.opts);
	const url = URL.createObjectURL(blob);
	const img = new Image();
	img.src = url;
	try {
		await img.decode();
		return url;
	} catch {
		URL.revokeObjectURL(url);
		return URL.createObjectURL(await decodeAvif(blob));
	}
}
