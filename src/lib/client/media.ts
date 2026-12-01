// Authenticated media: bytes come from the SDK (which also decrypts them) and become blob URLs.
// Never a bare <img src="mxc…">. Requests are deduplicated and the URLs kept in an LRU.

import { sdk } from './bridge.ts';

interface Entry {
	url: string;
	size: number;
}

// Decoded images are what costs memory; these are the encoded bytes behind them. Enough for a
// few hundred photos and every avatar on screen.
const MAX_BYTES = 96 * 1024 * 1024;
const cache = new Map<string, Entry>();
const inflight = new Map<string, Promise<string>>();
let total = 0;

function touch(key: string, e: Entry) {
	cache.delete(key);
	cache.set(key, e);
}

function evict() {
	for (const [key, e] of cache) {
		if (total <= MAX_BYTES) break;
		URL.revokeObjectURL(e.url);
		cache.delete(key);
		total -= e.size;
	}
}

async function load(key: string, fetcher: () => Promise<{ data: ArrayBuffer; mimetype?: string } | Blob>, mimetype?: string): Promise<string> {
	const hit = cache.get(key);
	if (hit) {
		touch(key, hit);
		return hit.url;
	}
	let p = inflight.get(key);
	if (!p) {
		p = fetcher()
			.then((got) => {
				const blob = got instanceof Blob ? got : new Blob([got.data], { type: got.mimetype ?? mimetype ?? '' });
				const url = URL.createObjectURL(blob);
				cache.set(key, { url, size: blob.size });
				total += blob.size;
				evict();
				return url;
			})
			.finally(() => inflight.delete(key));
		inflight.set(key, p);
	}
	return p;
}

type MediaOpts = { width?: number; height?: number; mimetype?: string; animated?: boolean };

function mediaKey(source: string, opts: MediaOpts) {
	const dpr = Math.min(devicePixelRatio || 1, 2);
	const w = opts.width ? Math.round(opts.width * dpr) : undefined;
	const h = opts.height ? Math.round(opts.height * dpr) : undefined;
	return { key: `${source}|${w ?? ''}x${h ?? ''}|${opts.animated ? 'a' : ''}`, w, h };
}

/** A media file (or a thumbnail of it, when a size is given). */
export function mediaUrl(source: string, opts: MediaOpts = {}): Promise<string> {
	const { key, w, h } = mediaKey(source, opts);
	return load(key, () => sdk.media({ source, width: w, height: h, animated: opts.animated }), opts.mimetype);
}

/** The media file's URL if it's already loaded: shown on the first frame, without a flash. */
export function mediaNow(source: string, opts: MediaOpts = {}): string | undefined {
	const { key } = mediaKey(source, opts);
	const hit = cache.get(key);
	if (hit) touch(key, hit);
	return hit?.url;
}

// Avatars are kept on this device too (Cache Storage), so a visit shows them without waiting for
// the SDK and the server. They're small and change by getting a new mxc:// URI, so a kept one
// never goes stale; the oldest go once there are a few thousand.
const AVATARS = 'chat-avatars-1';
const AVATARS_KEPT = 4000;
let avatarStore: Promise<Cache | undefined> | undefined;
const avatars = () => (avatarStore ??= 'caches' in globalThis ? caches.open(AVATARS).catch(() => undefined) : Promise.resolve(undefined));
let stored = 0;

function bucketOf(size: number) {
	const px = Math.round(size * Math.min(devicePixelRatio || 1, 2));
	// Servers keep a few standard sizes; ask for one so thumbnails are cached server-side.
	return px <= 32 ? 32 : px <= 64 ? 64 : px <= 96 ? 96 : px <= 128 ? 128 : 256;
}

/** The avatar's URL if it's already loaded: shown on the first frame, without a flash. */
export function avatarNow(mxc: string, size: number): string | undefined {
	const key = `${mxc}|${bucketOf(size)}`;
	const hit = cache.get(key);
	if (hit) touch(key, hit);
	return hit?.url;
}

/** A square thumbnail of an mxc:// URL (avatars). */
export function avatarUrl(mxc: string, size: number): Promise<string> {
	const bucket = bucketOf(size);
	return load(
		`${mxc}|${bucket}`,
		async () => {
			const store = await avatars();
			const url = `https://avatar.invalid/${bucket}/${encodeURIComponent(mxc)}`;
			const kept = await store?.match(url).catch(() => undefined);
			if (kept) return kept.blob();
			const got = await sdk.mxcThumbnail({ mxc, size: bucket });
			if (store) {
				const copy = got.data.slice(0);
				void store
					.put(url, new Response(copy, { headers: { 'content-type': 'image/jpeg' } }))
					.then(async () => {
						if (++stored % 200 !== 0) return;
						const keys = await store.keys();
						for (const k of keys.slice(0, Math.max(0, keys.length - AVATARS_KEPT))) await store.delete(k);
					})
					.catch(() => {});
			}
			return got;
		},
		'image/jpeg'
	);
}

/** Save a media file to disk. */
export async function download(source: string, filename: string, mimetype?: string) {
	const url = await mediaUrl(source, { mimetype });
	const a = document.createElement('a');
	a.href = url;
	a.download = filename;
	a.click();
}
