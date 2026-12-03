// Prepares files for upload: kind, dimensions, duration and a thumbnail, measured in the browser.

import type { OutgoingAttachment } from '#lib/protocol.ts';
import { roomState } from './api.ts';
import { compressible, encode, PHOTO_SIDE, renamed, strip, strippable } from './image.ts';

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
export const compresses = (p: Pending) => p.kind === 'image' && compressible(p.file.type);
/** Whether the original's metadata can be taken out without drawing it again. */
export const canStrip = (p: Pending) => p.kind === 'image' && strippable(p.file.type);

export function pending(file: File): Pending {
	const kind = file.type.startsWith('image/') ? 'image' : file.type.startsWith('video/') ? 'video' : file.type.startsWith('audio/') ? 'audio' : 'file';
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

function videoMeta(url: string): Promise<{ width: number; height: number; durationMs: number; frame?: HTMLVideoElement }> {
	return new Promise((resolve) => {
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
	const base: OutgoingAttachment = {
		...target,
		localId: p.localId,
		filename: p.file.name || `file-${Date.now()}`,
		mimetype: p.file.type || 'application/octet-stream',
		kind: p.kind,
		data: await p.file.arrayBuffer()
	};
	const type = opts.bridged ? 'jpeg' : 'avif';
	if (compresses(p) && !p.original) {
		try {
			const small = await encode(p.file, { maxSide: PHOTO_SIDE, type });
			// Never larger than what was picked: a small, already well-compressed picture stays as it is.
			if (small.data.byteLength < base.data.byteLength || p.file.type === 'image/heic' || p.file.type === 'image/heif') {
				base.data = small.data;
				base.mimetype = small.mimetype;
				base.filename = renamed(base.filename, type === 'jpeg' ? 'jpg' : 'avif');
			}
		} catch (e) {
			console.warn('[attachments] could not compress', e);
		}
	} else if (p.original && p.strip && canStrip(p)) {
		const clean = await strip(p.file);
		if (clean) base.data = await clean.arrayBuffer();
	}
	try {
		if (p.kind === 'image' && p.file.type !== 'image/svg+xml') {
			const bmp = await createImageBitmap(new Blob([base.data], { type: base.mimetype }), { imageOrientation: 'from-image' });
			base.width = bmp.width;
			base.height = bmp.height;
			// Big images get a thumbnail so timelines don't download the original.
			if (Math.max(bmp.width, bmp.height) > THUMB && p.file.type !== 'image/gif') {
				const small = await encode(new Blob([base.data], { type: base.mimetype }), { maxSide: THUMB, type }).catch(() => undefined);
				base.thumbnail = small ?? (await thumbnail(bmp, bmp.width, bmp.height));
			}
			bmp.close();
		} else if (p.kind === 'video' && p.preview) {
			const meta = await videoMeta(p.preview);
			base.width = meta.width || undefined;
			base.height = meta.height || undefined;
			base.durationMs = meta.durationMs || undefined;
			if (meta.frame && meta.width) base.thumbnail = await thumbnail(meta.frame, meta.width, meta.height);
		} else if (p.kind === 'audio') {
			const url = URL.createObjectURL(p.file);
			const a = new Audio(url);
			base.durationMs = await new Promise((r) => {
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
