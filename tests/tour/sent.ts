// What the tour's photo and video stops sent, read back from the server: the first photo sent to quiet-room
// made small (AVIF, at most 2560 a side, no metadata), and the second, if there is one, the
// original with its metadata taken out (the same format, no camera, no place).

import { rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';

const AS = 'showcase-as-token';
const as = (hs: string, path: string) => `${hs}${path}${path.includes('?') ? '&' : '?'}user_id=${encodeURIComponent('@jules:example.org')}`;
const get = async (hs: string, path: string) => (await fetch(as(hs, path), { headers: { Authorization: `Bearer ${AS}` } })).json();

/**
 * What's wrong with what was sent to `hs` in the pass `pass` (light, desktop-dark…), as lines named
 * for the stop that sent it, so a rerun of that stop clears them; nothing if no photo was sent.
 */
export async function checkSent(hs: string, pass: string, from: 'iphone' | 'web'): Promise<string[]> {
	const sent = `attachment-sent-${pass}`, orig = `attachment-original-${pass}`;
	const joined: { joined_rooms: string[] } = await get(hs, '/_matrix/client/v3/joined_rooms');
	let quiet: string | undefined;
	for (const r of joined.joined_rooms) {
		const n = await get(hs, `/_matrix/client/v3/rooms/${encodeURIComponent(r)}/state/m.room.name/`).catch(() => ({}));
		if (n.name === 'quiet-room') quiet = r;
	}
	if (!quiet) return [`${sent}: no quiet-room`];
	const page: { chunk: { type: string; content: Record<string, any> }[] } = await get(hs, `/_matrix/client/v3/rooms/${encodeURIComponent(quiet)}/messages?dir=f&limit=50`);
	const photos = page.chunk.filter((e) => e.type === 'm.room.message' && e.content.msgtype === 'm.image');
	const out: string[] = [];
	const bytes = async (mxc: string) => {
		const [server, id] = mxc.slice(6).split('/');
		const res = await fetch(as(hs, `/_matrix/client/v1/media/download/${server}/${id}`), { headers: { Authorization: `Bearer ${AS}` } });
		return new Uint8Array(await res.arrayBuffer());
	};
	const says = (b: Uint8Array, text: string) => Buffer.from(b).includes(Buffer.from(text));
	const [small, original] = photos;
	if (small) {
		const info = small.content.info ?? {};
		if (info.mimetype !== 'image/avif') out.push(`${sent}: the photo went as ${info.mimetype}, not AVIF`);
		if (Math.max(info.w ?? 0, info.h ?? 0) > 2560) out.push(`${sent}: the photo went at ${info.w}×${info.h}, over 2560 a side`);
		const b = await bytes(small.content.url);
		if (says(b, 'iPhone 17 Pro') || says(b, 'Exif\0\0')) out.push(`${sent}: the photo went with its metadata`);
	}
	if (original) {
		const info = original.content.info ?? {};
		if (info.mimetype !== 'image/jpeg') out.push(`${orig}: the original went as ${info.mimetype}, not as it was (JPEG)`);
		const b = await bytes(original.content.url);
		if (says(b, 'iPhone 17 Pro') || says(b, 'Apple')) out.push(`${orig}: the original went with its camera in it, after Remove metadata`);
		// 2400×1600, as picked: not made small.
		if (info.w && info.w !== 2400) out.push(`${orig}: the original went at ${info.w}×${info.h}, not as picked (2400×1600)`);
	}
	// A video: made AV1, in MP4.
	const video = page.chunk.find((e) => e.type === 'm.room.message' && e.content.msgtype === 'm.video');
	if (video) {
		const name = `video-sent-${pass}`;
		const info = video.content.info ?? {};
		if (info.mimetype !== 'video/mp4') out.push(`${name}: the video went as ${info.mimetype}, not MP4`);
		const b = await bytes(video.content.url);
		if (!says(b, 'av01')) out.push(`${name}: the video isn’t AV1`);
		if (Math.min(info.w ?? 0, info.h ?? 0) > 1080) out.push(`${name}: the video went at ${info.w}×${info.h}, over 1080p`);
		// Decodes whole, and from the iPhone at 10 bits in BT.709: at 8, a dark gradient goes to blocks.
		const file = `${tmpdir()}/tour-${name}-${process.pid}.mp4`;
		writeFileSync(file, b);
		const probe = await Bun.$`ffprobe -v error -select_streams v -show_entries stream=pix_fmt,color_primaries,color_transfer,color_space -of json ${file}`.quiet().nothrow();
		const stream = JSON.parse(probe.stdout.toString() || '{}').streams?.[0] ?? {};
		const decode = await Bun.$`ffmpeg -v error -i ${file} -f null -`.quiet().nothrow();
		rmSync(file, { force: true });
		if (decode.exitCode || decode.stderr.toString().trim()) out.push(`${name}: the video doesn’t decode: ${decode.stderr.toString().trim().split('\n')[0]}`);
		if (from === 'iphone') {
			if (stream.pix_fmt !== 'yuv420p10le') out.push(`${name}: the video went as ${stream.pix_fmt}, not 10-bit`);
			if (stream.color_primaries !== 'bt709' || stream.color_transfer !== 'bt709' || stream.color_space !== 'bt709') out.push(`${name}: the video’s colour isn’t BT.709 (${stream.color_primaries}/${stream.color_transfer}/${stream.color_space})`);
		}
	}
	return out;
}
