// Last resort for AVIF profiles the browser's native image decoder can't display.
import decode from '@jsquash/avif/decode.js';

self.onmessage = async ({ data }: MessageEvent<Blob>) => {
	try {
		const pixels = await decode(await data.arrayBuffer());
		if (!pixels) throw new Error('Invalid AVIF');
		const canvas = new OffscreenCanvas(pixels.width, pixels.height);
		canvas.getContext('2d')!.putImageData(pixels, 0, 0);
		self.postMessage(await canvas.convertToBlob({ type: 'image/png' }));
	} catch {
		self.postMessage(null);
	}
};
