// A picture read, made small and written again, off the page's thread.
import { avif } from './avif';

self.onmessage = async ({ data: { id, blob, side, type } }: MessageEvent<{ id: number; blob: Blob; side: number; type: 'avif' | 'jpeg' }>) => {
	const say = (what: object) => (self as unknown as Worker).postMessage({ id, ...what });
	try {
		const bmp = await createImageBitmap(blob, { imageOrientation: 'from-image' }), scale = Math.min(1, side / Math.max(bmp.width, bmp.height));
		const width = Math.max(1, Math.round(bmp.width * scale)), height = Math.max(1, Math.round(bmp.height * scale));
		const canvas = new OffscreenCanvas(width, height), ctx = canvas.getContext('2d', { willReadFrequently: type === 'avif' })!;
		ctx.imageSmoothingQuality = 'high';
		ctx.drawImage(bmp, 0, 0, width, height), bmp.close();
		const jpeg = () => canvas.convertToBlob({ type: 'image/jpeg', quality: 0.85 });
		const made = type === 'jpeg' ? await jpeg() : await avif(ctx.getImageData(0, 0, width, height)).catch((e) => (console.warn('[image] no AVIF, a JPEG instead', e), jpeg()));
		say({ made: { data: await made.arrayBuffer(), mimetype: made.type, width, height } });
	} catch (e) {
		say({ error: String(e) });
	}
};
