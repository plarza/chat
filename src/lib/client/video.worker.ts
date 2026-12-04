// Videos made 10-bit AV1 by SVT-AV1 (svtav1.ts), off the page's thread. Started by static/encode.html,
// whose isolation (Document-Isolation-Policy) gives it the SharedArrayBuffer SVT-AV1's threads need.

import { registerEncoder } from 'mediabunny';
import { SvtAv1Encoder } from './svtav1.ts';
import { convert } from './video-convert.ts';

registerEncoder(SvtAv1Encoder);

type Ask = { id: number; file: Blob };

self.onmessage = (e: MessageEvent<{ port: MessagePort }>) => {
	const port = e.data.port;
	port.onmessage = async ({ data: { id, file } }: MessageEvent<Ask>) => {
		try {
			const made = await convert(file, (progress) => port.postMessage({ id, progress }));
			port.postMessage({ id, made }, made ? [made.data] : []);
		} catch (err) {
			port.postMessage({ id, error: String(err) });
		}
	};
	port.postMessage({ ready: true });
};
