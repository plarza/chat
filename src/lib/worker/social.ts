// Typing, and media: authenticated, and decrypted by the engine. The UI turns the bytes into
// blob URLs. Spaces, members and people are the engine's (rooms.ts passes them on).

import { emit, topicStarter } from './hub';
import { handle } from './hub';
import { requireClient, whenStopped } from './session';

// A room's typing: the engine says who as it changes, and once when asked.
topicStarter('typing', async (topic) => {
	await requireClient().subscribe(topic);
});

whenStopped(() => emit('spaces', []));

// web.rs already made a standalone JS copy. Transfer that allocation directly to the tab.
function asBuffer(bytes: Uint8Array): ArrayBuffer {
	if (bytes.buffer instanceof ArrayBuffer && !bytes.byteOffset && bytes.byteLength === bytes.buffer.byteLength) return bytes.buffer;
	return bytes.slice().buffer;
}

handle('media', async (a: { source: string; width?: number; height?: number; animated?: boolean; reload?: boolean }) => {
	const w = a.width && a.height ? Math.round(a.width) : undefined;
	const h = a.width && a.height ? Math.round(a.height) : undefined;
	const [bytes, mimetype] = await requireClient().media(a.source, w, h, a.animated, a.reload);
	return { data: asBuffer(bytes as Uint8Array), mimetype: mimetype as string | undefined };
});

handle('mxcThumbnail', async (a: { mxc: string; size: number }) => {
	const s = Math.round(a.size);
	const [bytes] = await requireClient().media(JSON.stringify({ url: a.mxc }), s, s, false);
	return { data: asBuffer(bytes as Uint8Array) };
});

handle('uploadMedia', (a: { data: ArrayBuffer; mimetype: string }) => requireClient().uploadMedia(new Uint8Array(a.data), a.mimetype));
