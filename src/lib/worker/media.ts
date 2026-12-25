// Bytes: pictures and files, down and up. They cross as Blobs, which the browser hands over by
// reference, so a video isn't copied from tab to worker and back.

import { blurhash } from '#lib/core/core.js';
import { requireClient } from './session';
import { handle } from './topics';
import type { OutgoingAttachment } from '#lib/protocol.ts';

handle('media', async (a: { source: string; width?: number; height?: number; animated?: boolean; reload?: boolean }) => {
	const size = a.width && a.height ? [Math.round(a.width), Math.round(a.height)] : [];
	const [bytes, mimetype] = (await requireClient().media(a.source, size[0], size[1], a.animated, a.reload)) as [Uint8Array<ArrayBuffer>, string | undefined];
	return { data: new Blob([bytes], { type: mimetype }), mimetype };
});

handle('mxcThumbnail', async (a: { mxc: string; size: number }) => {
	const s = Math.round(a.size);
	const [bytes] = (await requireClient().media(JSON.stringify({ url: a.mxc }), s, s, false)) as [Uint8Array<ArrayBuffer>];
	return { data: new Blob([bytes]) };
});

handle('blurhash', (a: { rgba: Uint8Array; width: number; height: number }) => blurhash(a.rgba, a.width, a.height));

const read = async (data: Blob) => new Uint8Array(await data.arrayBuffer());

handle('uploadMedia', async (a: { data: Blob; mimetype: string }) => requireClient().uploadMedia(await read(a.data), a.mimetype));

handle('sendAttachment', async ({ data, thumbnail, ...rest }: Omit<OutgoingAttachment, 'data' | 'thumbnail'> & { data: Blob; thumbnail?: { data: Blob; mimetype: string; width: number; height: number } }) => {
	const args = { ...rest, thumbnail: thumbnail && { mimetype: thumbnail.mimetype, width: thumbnail.width, height: thumbnail.height } };
	await requireClient().sendAttachment(JSON.stringify(args), await read(data), thumbnail && (await read(thumbnail.data)));
});
