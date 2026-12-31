import type { Encoded } from './image.ts';

let idle: { worker: Worker; timer: ReturnType<typeof setTimeout> } | undefined;

export function compatibleVideo(file: File, progress?: (fraction: number) => void, max?: number): Promise<ArrayBuffer | undefined> {
	return new Promise((resolve) => {
		const worker = idle?.worker ?? new Worker(new URL('./video.worker.ts', import.meta.url), { type: 'module' });
		clearTimeout(idle?.timer);
		idle = undefined;
		let timer: ReturnType<typeof setTimeout>;
		const finish = (data?: ArrayBuffer, compatible = false) => {
			clearTimeout(timer);
			worker.onmessage = worker.onmessageerror = worker.onerror = null;
			// A batch of MP4s needs the parser once. Never keep conversion buffers.
			if (compatible && !idle) {
				idle = { worker, timer: setTimeout(() => {
					worker.terminate();
					idle = undefined;
				}, 10_000) };
			} else worker.terminate();
			resolve(data);
		};
		let last = -1;
		function observe(fraction: number) {
			if (fraction <= last) return;
			last = fraction;
			clearTimeout(timer);
			timer = setTimeout(finish, 30_000);
			progress?.(fraction);
		}
		worker.onmessage = ({ data }) => {
			if (typeof data.progress === 'number') return observe(data.progress);
			if (data.error) console.warn('[video]', data.error);
			finish(data.data, data.compatible);
		};
		worker.onmessageerror = worker.onerror = () => finish();
		observe(0);
		worker.postMessage({ file, max });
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
