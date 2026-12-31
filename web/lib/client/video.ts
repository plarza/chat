import type { Encoded } from './image.ts';

/** The film as one that plays everywhere (video.worker.ts), or undefined where it is that already, or can't be made one: then it goes as it is. */
export function compatibleVideo(file: File, progress?: (fraction: number) => void, max?: number): Promise<Blob | undefined> {
	return new Promise((resolve) => {
		const worker = new Worker(new URL('./video.worker.ts', import.meta.url), { type: 'module' });
		let timer: ReturnType<typeof setTimeout>, last = -1;
		const finish = (made?: Blob) => { clearTimeout(timer), worker.terminate(), resolve(made); };
		const observe = (fraction: number) => {
			if (fraction <= last) return;
			last = fraction, clearTimeout(timer), timer = setTimeout(finish, 32768), progress?.(fraction);
		};
		worker.onmessage = ({ data }: MessageEvent<{ progress?: number; error?: string; data?: Blob }>) => {
			if (data.progress !== undefined) return observe(data.progress);
			if (data.error) console.warn('[video]', data.error);
			finish(data.data);
		};
		worker.onmessageerror = worker.onerror = () => finish();
		observe(0), worker.postMessage({ file, max });
	});
}

interface Metadata {
	width?: number;
	height?: number;
	durationMs?: number;
	thumbnail?: Encoded;
}

/** Measure the actual upload. A failed seek still leaves the dimensions and duration. */
export async function measure(file: Blob, thumbnail?: (source: CanvasImageSource, w: number, h: number) => Promise<Encoded>): Promise<Metadata> {
	const el = document.createElement(thumbnail ? 'video' : 'audio');
	const url = URL.createObjectURL(file);
	const meta: Metadata = {};
	let timer: ReturnType<typeof setTimeout> | undefined;
	try {
		el.muted = true;
		el.preload = 'metadata';
		await new Promise<void>((resolve) => {
			timer = setTimeout(resolve, 5000);
			el.onerror = () => resolve();
			el.onloadedmetadata = () => {
				if (Number.isFinite(el.duration)) meta.durationMs = Math.round(el.duration * 1000);
				if (!(el instanceof HTMLVideoElement) || !el.videoWidth) return resolve();
				meta.width = el.videoWidth;
				meta.height = el.videoHeight;
				el.onseeked = () => resolve();
				el.currentTime = Math.min(1, (meta.durationMs ?? 0) / 2000);
			};
			el.src = url;
		});
		if (thumbnail && el instanceof HTMLVideoElement && el.readyState >= 2 && meta.width && meta.height) {
			meta.thumbnail = await thumbnail(el, meta.width, meta.height).catch(() => undefined);
		}
		return meta;
	} finally {
		clearTimeout(timer);
		el.onloadedmetadata = el.onseeked = el.onerror = null;
		el.removeAttribute('src');
		el.load();
		URL.revokeObjectURL(url);
	}
}
