// AVIF encoding off the page's thread (libavif, as WebAssembly).
import encode from '@jsquash/avif/encode.js';

self.onmessage = async (e: MessageEvent<{ id: number; image: ImageData; quality: number }>) => {
	const { id, image, quality } = e.data;
	try {
		// Speed 8: a 2400×1600 photo in about a second, 5% larger than at the default's five.
		const data = await encode(image, { quality, speed: 8 });
		(self as unknown as Worker).postMessage({ id, data }, [data]);
	} catch (err) {
		(self as unknown as Worker).postMessage({ id, error: String(err) });
	}
};
