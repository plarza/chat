// Prepares files for upload: kind, dimensions, duration and a thumbnail, measured in the browser.

import type { OutgoingAttachment } from '#lib/protocol.ts';
import { sdk } from './bridge.ts';
import { api } from './api.ts';
import { bytes } from './format.ts';
import { session } from './state.svelte.ts';
import { compatibleVideo, measure } from './video.ts';
import { compressible, encode, PHOTO_SIDE, renamed, strip, strippable, type Encoded } from './image.ts';

let limit: { server: string; value: Promise<number | undefined> } | undefined;

/** Start on selection. Older homeservers may not advertise a limit. */
export function uploadLimit() {
	const server = session.value.homeserver;
	if (!server) return;
	if (limit?.server === server) return limit.value;
	const value = api.get('/_matrix/client/v1/media/config')
		.catch(() => api.get('/_matrix/media/v3/config'))
		.then((config) => {
			const size = config?.['m.upload.size'];
			return typeof size === 'number' && Number.isSafeInteger(size) && size > 0 ? size : undefined;
		})
		.catch(() => {
			if (limit?.server === server) limit = undefined;
			return undefined;
		});
	limit = { server, value };
	return value;
}

/** Whether a chat is bridged (WhatsApp, Discord and the like): a bridge says so in the room's state. */
export function bridged(roomId: string): Promise<boolean> {
	return sdk.isBridged(roomId).catch(() => false);
}

export interface Pending {
	localId: string;
	file: File;
	kind: OutgoingAttachment['kind'];
	/** Object URL for the composer preview. */
	preview?: string;
	/** A photo goes as it is, not made small (AVIF, at most 2560 a side, without its metadata). */
	original?: boolean;
	/** The original goes without its metadata (EXIF, location, XMP): only the bytes about it change. */
	strip?: boolean;
}

/** Whether a photo is made small when it's sent: one the browser can draw that isn't moving. */
const made = new WeakMap<Blob, Map<string, Promise<Encoded>>>();
/** The photo made small for sending, made once: its details ask first, and sending reuses it. */
export function smaller(file: Blob, type: 'avif' | 'jpeg' = 'avif'): Promise<Encoded> {
	let byType = made.get(file);
	if (!byType) made.set(file, (byType = new Map()));
	let p = byType.get(type);
	if (!p) {
		p = encode(file, { maxSide: PHOTO_SIDE, type });
		p.catch(() => byType!.delete(type));
		byType.set(type, p);
	}
	return p;
}

export const compresses = (p: Pending) => p.kind === 'image' && compressible(p.file.type);
/** Whether the original's metadata can be taken out without drawing it again. */
export const canStrip = (p: Pending) => p.kind === 'image' && strippable(p.file.type);

/**
 * Picked files' bytes, read as they're picked. Safari on the iPhone hands over files it can stop
 * letting the page read (after the page has been in the background, or a while): sent later, they
 * failed. Not for very large ones, which would sit in memory twice.
 */
const copies = new WeakMap<File, Promise<File>>();
const COPY_UP_TO = 128 * 1024 * 1024;

/** The picked file, or the copy of it read as it was picked. */
async function readable(file: File): Promise<File> {
	return (await copies.get(file)?.catch(() => undefined)) ?? file;
}

export function pending(file: File): Pending {
	void uploadLimit();
	if (!file.type || file.type === 'application/octet-stream') {
		const types: Record<string, string> = { mp4: 'video/mp4', m4v: 'video/mp4', mov: 'video/quicktime', webm: 'video/webm', mkv: 'video/x-matroska' };
		const type = types[file.name.split('.').pop()!.toLowerCase()];
		if (type) file = new File([file], file.name, { type, lastModified: file.lastModified });
	}
	const kind = file.type.startsWith('image/') ? 'image' : file.type.startsWith('video/') ? 'video' : file.type.startsWith('audio/') ? 'audio' : 'file';
	// Only WebKit needs an eager copy. Ordinary desktop picks stay disk-backed until send.
	if (/AppleWebKit/.test(navigator.userAgent) && !/Chrome|Chromium/.test(navigator.userAgent) && file.size <= COPY_UP_TO) {
		copies.set(file, file.arrayBuffer().then((b) => new File([b], file.name, { type: file.type, lastModified: file.lastModified })).catch(() => file));
	}
	return {
		localId: crypto.randomUUID(),
		file,
		kind,
		preview: kind === 'image' || kind === 'video' ? URL.createObjectURL(file) : undefined
	};
}

/** The JPEG beside a photo or video: what a chat and a grid show, so neither decodes the photo itself. */
const THUMB = 1024;

async function thumbnail(source: CanvasImageSource, w: number, h: number) {
	const scale = Math.min(1, THUMB / Math.max(w, h));
	const tw = Math.max(1, Math.round(w * scale));
	const th = Math.max(1, Math.round(h * scale));
	const canvas = new OffscreenCanvas(tw, th);
	canvas.getContext('2d')!.drawImage(source, 0, 0, tw, th);
	const blob = await canvas.convertToBlob({ type: 'image/jpeg', quality: 0.7 });
	return { data: await blob.arrayBuffer(), mimetype: 'image/jpeg', width: tw, height: th };
}

/** A blur of a picture, shown until its thumbnail is there. */
async function blur(source: CanvasImageSource, w: number, h: number): Promise<string | undefined> {
	const scale = Math.min(1, 32 / Math.max(w, h));
	const width = Math.max(1, Math.round(w * scale));
	const height = Math.max(1, Math.round(h * scale));
	const context = new OffscreenCanvas(width, height).getContext('2d', { willReadFrequently: true })!;
	context.drawImage(source, 0, 0, width, height);
	return sdk.blurhash({ rgba: new Uint8Array(context.getImageData(0, 0, width, height).data), width, height }).catch(() => undefined);
}

/**
 * Ready to send. A photo is made small (AVIF; JPEG in a bridged chat, since WhatsApp and the like
 * take nothing else), unless it goes as the original, which can go without its metadata.
 */
export async function prepare(
	p: Pending,
	target: Pick<OutgoingAttachment, 'roomId' | 'threadRoot' | 'replyTo' | 'caption' | 'mentions' | 'emotes'>,
	opts: { bridged?: boolean; progress?: (fraction: number) => void } = {}
): Promise<OutgoingAttachment> {
	const max = await uploadLimit();
	const check = (size: number) => {
		if (max && size > max) {
			const hint = p.original && p.kind === 'video' ? ' Turn off Original file to compress it.' : '';
			throw new Error(`${p.file.name} exceeds the server’s ${bytes(max)} upload limit.${hint}`);
		}
	};
	if (p.original && !p.strip || (p.kind !== 'video' && !compresses(p))) check(p.file.size);
	const file = await readable(p.file);
	const filename = file.name || `file-${Date.now()}`;
	const common = { ...target, localId: p.localId, filename, mimetype: file.type || 'application/octet-stream', kind: p.kind };
	if (p.kind === 'video') {
		const converted = !p.original && await compatibleVideo(file, opts.progress, max).catch(() => undefined);
		if (converted && converted.byteLength && (!max || converted.byteLength <= max)) {
			const meta = await measure(new Blob([converted], { type: 'video/mp4' }), thumbnail);
			if (meta.width && meta.height && meta.thumbnail) {
				if (max && meta.thumbnail.data.byteLength > max) delete meta.thumbnail;
				return { ...common, ...meta, data: converted, filename: renamed(filename, 'mp4'), mimetype: 'video/mp4' };
			}
		}
		check(file.size);
		const meta = await measure(file, thumbnail);
		if (max && meta.thumbnail && meta.thumbnail.data.byteLength > max) delete meta.thumbnail;
		return { ...common, ...meta, data: await file.arrayBuffer() };
	}
	const type = opts.bridged ? 'jpeg' : 'avif';
	let encoded: Encoded | undefined;
	let original: Blob = file;
	if (compresses(p) && !p.original) {
		try {
			// Made already if its details were asked for; otherwise from the copy read as it was picked.
			const small = await (made.get(p.file)?.get(type)?.catch(() => smaller(file, type)) ?? smaller(file, type));
			// Never larger than what was picked: a small, already well-compressed picture stays as it is.
			if (small.data.byteLength < file.size || file.type === 'image/heic' || file.type === 'image/heif') {
				encoded = small;
				common.mimetype = small.mimetype;
				common.filename = renamed(filename, small.mimetype === 'image/jpeg' ? 'jpg' : 'avif');
				// The SDK transfers ownership of the buffer. Never reuse it on a retry.
				made.delete(p.file);
				made.delete(file);
			}
		} catch (e) {
			console.warn('[attachments] could not compress', e);
		}
	} else if (p.original && p.strip && canStrip(p)) {
		const clean = await strip(file);
		if (clean) original = clean;
	}
	check(encoded?.data.byteLength ?? original.size);
	const base: OutgoingAttachment = { ...common, data: encoded?.data ?? await original.arrayBuffer() };
	try {
		if (p.kind === 'image' && file.type !== 'image/svg+xml') {
			const bmp = await createImageBitmap(new Blob([base.data], { type: base.mimetype }), { imageOrientation: 'from-image' });
			base.width = bmp.width;
			base.height = bmp.height;
			if (Math.max(bmp.width, bmp.height) > THUMB && file.type !== 'image/gif') base.thumbnail = await thumbnail(bmp, bmp.width, bmp.height);
			base.blurhash = await blur(bmp, bmp.width, bmp.height);
			bmp.close();
		} else if (p.kind === 'audio') {
			Object.assign(base, await measure(file));
		}
	} catch (e) {
		console.warn('[attachments] could not measure', e);
	}
	if (max && base.thumbnail && base.thumbnail.data.byteLength > max) delete base.thumbnail;
	return base;
}
