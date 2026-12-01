// Prepares files for upload: kind, dimensions, duration and a thumbnail, measured in the browser.

import type { OutgoingAttachment } from '#lib/protocol.ts';

export interface Pending {
	localId: string;
	file: File;
	kind: OutgoingAttachment['kind'];
	/** Object URL for the composer preview. */
	preview?: string;
}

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

export async function prepare(p: Pending, target: Pick<OutgoingAttachment, 'roomId' | 'threadRoot' | 'replyTo' | 'caption' | 'mentions' | 'emotes'>): Promise<OutgoingAttachment> {
	const base: OutgoingAttachment = {
		...target,
		localId: p.localId,
		filename: p.file.name || `file-${Date.now()}`,
		mimetype: p.file.type || 'application/octet-stream',
		kind: p.kind,
		data: await p.file.arrayBuffer()
	};
	try {
		if (p.kind === 'image' && p.file.type !== 'image/svg+xml') {
			const bmp = await createImageBitmap(p.file);
			base.width = bmp.width;
			base.height = bmp.height;
			// Big images get a thumbnail so timelines don't download the original.
			if (Math.max(bmp.width, bmp.height) > THUMB && p.file.type !== 'image/gif') base.thumbnail = await thumbnail(bmp, bmp.width, bmp.height);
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
