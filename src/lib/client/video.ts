// A video made AV1 for sending, through mediabunny: upright, at most 1080p on its short side, as
// MP4 with its sound. As the iPhone's VideoEncoding.swift.
//
// 10-bit by SVT-AV1 (svtav1.ts) where the page can isolate static/encode.html (Chrome's
// Document-Isolation-Policy); otherwise 8-bit by the browser's own encoder (WebCodecs), whose dark
// gradients can go to blocks; where it has none (Safari), it goes as it was picked.

import workerUrl from './video.worker.ts?worker&url';
import { convert, type MadeVideo } from './video-convert.ts';

export type { MadeVideo };

export async function av1(file: Blob, onProgress?: (p: number) => void): Promise<MadeVideo | undefined> {
	const port = await isolated();
	if (port) {
		try {
			return await inWorker(port, file, onProgress);
		} catch (e) {
			console.warn('[video] SVT-AV1 failed', e);
		}
	}
	return convert(file, onProgress);
}

let frame: Promise<MessagePort | undefined> | undefined;
/** The worker in static/encode.html, if the browser isolates it; started once. */
function isolated(): Promise<MessagePort | undefined> {
	return (frame ??= new Promise((resolve) => {
		if (typeof document === 'undefined') return resolve(undefined);
		const iframe = document.createElement('iframe');
		iframe.hidden = true;
		iframe.src = '/encode.html';
		const done = (port: MessagePort | undefined) => {
			removeEventListener('message', onMessage);
			clearTimeout(timer);
			if (!port) iframe.remove();
			resolve(port);
		};
		const onMessage = (e: MessageEvent) => {
			if (e.source !== iframe.contentWindow || e.origin !== location.origin) return;
			if (!e.data?.encode) return done(undefined);
			const channel = new MessageChannel();
			channel.port1.onmessage = (m) => {
				if (!m.data?.ready) return;
				channel.port1.onmessage = null;
				done(channel.port1);
			};
			iframe.contentWindow!.postMessage({ worker: workerUrl }, location.origin, [channel.port2]);
		};
		const timer = setTimeout(() => done(undefined), 10_000);
		addEventListener('message', onMessage);
		document.body.append(iframe);
	}));
}

let asked = 0;
/** No word from the encoder in this long: it died (a phone out of memory), and the video goes as it was picked. */
const STALLED = 120_000;
const waiting = new Map<number, { resolve: (m: MadeVideo | undefined) => void; reject: (e: Error) => void; onProgress?: (p: number) => void; alive: () => void }>();
function inWorker(port: MessagePort, file: Blob, onProgress?: (p: number) => void): Promise<MadeVideo | undefined> {
	port.onmessage ??= ({ data }) => {
		const w = waiting.get(data.id);
		if (!w) return;
		w.alive();
		if ('progress' in data) return w.onProgress?.(data.progress);
		waiting.delete(data.id);
		if (data.error) w.reject(new Error(data.error));
		else w.resolve(data.made);
	};
	const id = ++asked;
	return new Promise((resolve, reject) => {
		let timer: ReturnType<typeof setTimeout> | undefined;
		const alive = () => {
			clearTimeout(timer);
			timer = setTimeout(() => {
				waiting.delete(id);
				reject(new Error('The video encoder stopped answering'));
			}, STALLED);
		};
		const settle = <T,>(f: (v: T) => void) => (v: T) => (clearTimeout(timer), f(v));
		waiting.set(id, { resolve: settle(resolve), reject: settle(reject), onProgress, alive });
		alive();
		port.postMessage({ id, file });
	});
}
