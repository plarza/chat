// Prepares files for upload: kind, dimensions, duration and a thumbnail, measured in the browser.

import type { OutgoingAttachment } from '#lib/protocol.ts';
import { roomState } from './api.ts';
import type { MadeVideo } from './video.ts';
import { compressible, encode, PHOTO_SIDE, renamed, strip, strippable, type Encoded } from './image.ts';

const bridgedRooms = new Map<string, Promise<boolean>>();
/** Whether a chat is bridged (WhatsApp, Discord and the like): a bridge says so in the room's state. */
export function bridged(roomId: string): Promise<boolean> {
	let known = bridgedRooms.get(roomId);
	if (!known) {
		known = roomState(roomId).then(
			(state) => state.some((e) => e.type === 'm.bridge' || e.type === 'uk.half-shot.bridge'),
			() => false
		);
		bridgedRooms.set(roomId, known);
	}
	return known;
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

const videos = new WeakMap<Blob, Promise<MadeVideo | undefined>>();
/** A video made AV1 for sending, made once: started when it's picked, awaited when it's sent. */
function av1Video(file: Blob): Promise<MadeVideo | undefined> {
	let p = videos.get(file);
	if (!p) {
		// Loaded only for a video: the encoder's library stays out of everyone else's download.
		p = import('./video.ts').then((m) => m.av1(file)).catch((e) => (console.warn('[attachments] AV1 failed', e), undefined));
		videos.set(file, p);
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
	const kind = file.type.startsWith('image/') ? 'image' : file.type.startsWith('video/') ? 'video' : file.type.startsWith('audio/') ? 'audio' : 'file';
	if (file.size <= COPY_UP_TO) copies.set(file, file.arrayBuffer().then((b) => new File([b], file.name, { type: file.type, lastModified: file.lastModified })));
	// Made AV1 from now, so it's usually ready by Send.
	if (kind === 'video') void av1Video(file);
	return {
		localId: crypto.randomUUID(),
		file,
		kind,
		preview: kind === 'image' || kind === 'video' ? URL.createObjectURL(file) : undefined
	};
}

const THUMB = 800;

async function thumbnail(source: CanvasImageSource, w: number, h: number) {
	const scale = Math.min(1, THUMB / Math.max(w, h));
	const tw = Math.max(1, Math.round(w * scale));
	const th = Math.max(1, Math.round(h * scale));
	const canvas = new OffscreenCanvas(tw, th);
	canvas.getContext('2d')!.drawImage(source, 0, 0, tw, th);
	const blob = await canvas.convertToBlob({ type: 'image/jpeg', quality: 0.82 });
	return { data: await blob.arrayBuffer(), mimetype: 'image/jpeg', width: tw, height: th };
}

/** How long a video or a sound may take to say what it is: some never do (Safari, on a phone). */
const MEASURE_TIMEOUT = 10_000;

function videoMeta(url: string): Promise<{ width: number; height: number; durationMs: number; frame?: HTMLVideoElement }> {
	return new Promise((resolve) => {
		setTimeout(() => resolve({ width: 0, height: 0, durationMs: 0 }), MEASURE_TIMEOUT);
		const v = document.createElement('video');
		v.muted = true;
		v.preload = 'metadata';
		v.src = url;
		// The frame a second in (or halfway through a shorter one): the first is often black.
		v.onloadedmetadata = () => {
			v.currentTime = Math.min(1, v.duration / 2);
		};
		v.onseeked = () => resolve({ width: v.videoWidth, height: v.videoHeight, durationMs: Math.round(v.duration * 1000), frame: v });
		v.onerror = () => resolve({ width: 0, height: 0, durationMs: 0 });
	});
}

/**
 * Ready to send. A photo is made small (AVIF; JPEG in a bridged chat, since WhatsApp and the like
 * take nothing else), unless it goes as the original, which can go without its metadata.
 */
export async function prepare(
	p: Pending,
	target: Pick<OutgoingAttachment, 'roomId' | 'threadRoot' | 'replyTo' | 'caption' | 'mentions' | 'emotes'>,
	opts: { bridged?: boolean } = {}
): Promise<OutgoingAttachment> {
	const file = await readable(p.file);
	const base: OutgoingAttachment = {
		...target,
		localId: p.localId,
		filename: file.name || `file-${Date.now()}`,
		mimetype: file.type || 'application/octet-stream',
		kind: p.kind,
		data: await file.arrayBuffer()
	};
	const type = opts.bridged ? 'jpeg' : 'avif';
	/** The video as it goes, when it was made AV1. */
	let video: MadeVideo | undefined;
	if (compresses(p) && !p.original) {
		try {
			// Made already if its details were asked for; otherwise from the copy read as it was picked.
			const small = await (made.get(p.file)?.get(type)?.catch(() => smaller(file, type)) ?? smaller(file, type));
			// Never larger than what was picked: a small, already well-compressed picture stays as it is.
			if (small.data.byteLength < base.data.byteLength || file.type === 'image/heic' || file.type === 'image/heif') {
				base.data = small.data;
				base.mimetype = small.mimetype;
				base.filename = renamed(base.filename, small.mimetype === 'image/jpeg' ? 'jpg' : 'avif');
			}
		} catch (e) {
			console.warn('[attachments] could not compress', e);
		}
	} else if (p.kind === 'video' && !p.original && !opts.bridged) {
		// AV1, unless the original's asked for or the chat is bridged (WhatsApp and the like can't play it).
		const av1 = await av1Video(p.file);
		if (av1 && av1.data.byteLength < base.data.byteLength) {
			video = av1;
			base.data = av1.data;
			base.mimetype = av1.mimetype;
			base.filename = renamed(base.filename, 'mp4');
		}
	} else if (p.original && p.strip && canStrip(p)) {
		const clean = await strip(file);
		if (clean) base.data = await clean.arrayBuffer();
	}
	try {
		if (p.kind === 'image' && file.type !== 'image/svg+xml') {
			const bmp = await createImageBitmap(new Blob([base.data], { type: base.mimetype }), { imageOrientation: 'from-image' });
			base.width = bmp.width;
			base.height = bmp.height;
			// Big images get a thumbnail so timelines don't download the original.
			if (Math.max(bmp.width, bmp.height) > THUMB && file.type !== 'image/gif') {
				const small = await encode(new Blob([base.data], { type: base.mimetype }), { maxSide: THUMB, type }).catch(() => undefined);
				base.thumbnail = small ?? (await thumbnail(bmp, bmp.width, bmp.height));
			}
			bmp.close();
		} else if (p.kind === 'video' && p.preview) {
			const meta = await videoMeta(p.preview);
			base.width = video?.width ?? (meta.width || undefined);
			base.height = video?.height ?? (meta.height || undefined);
			base.durationMs = meta.durationMs || undefined;
			if (meta.frame && meta.width) base.thumbnail = await thumbnail(meta.frame, meta.width, meta.height);
		} else if (p.kind === 'audio') {
			const url = URL.createObjectURL(file);
			const a = new Audio(url);
			base.durationMs = await new Promise((r) => {
				setTimeout(() => r(undefined), MEASURE_TIMEOUT);
				a.onloadedmetadata = () => r(Math.round(a.duration * 1000));
				a.onerror = () => r(undefined);
			});
			URL.revokeObjectURL(url);
		}
	} catch (e) {
		console.warn('[attachments] could not measure', e);
	}
	return base;
}
