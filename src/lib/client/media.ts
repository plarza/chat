// Authenticated media: bytes come from the SDK (which also decrypts them) and become blob URLs.
// Never a bare <img src="mxc…">. Requests are deduplicated and the URLs kept in an LRU.

import { sdk } from './bridge.ts';

interface Entry {
	url: string;
	size: number;
}

const MAX_BYTES = 256 * 1024 * 1024;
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

async function load(key: string, fetcher: () => Promise<{ data: ArrayBuffer; mimetype?: string }>, mimetype?: string): Promise<string> {
	const hit = cache.get(key);
	if (hit) {
		touch(key, hit);
		return hit.url;
	}
	let p = inflight.get(key);
	if (!p) {
		p = fetcher()
			.then(({ data, mimetype: m }) => {
				const url = URL.createObjectURL(new Blob([data], { type: m ?? mimetype ?? '' }));
				cache.set(key, { url, size: data.byteLength });
				total += data.byteLength;
				evict();
				return url;
			})
			.finally(() => inflight.delete(key));
		inflight.set(key, p);
	}
	return p;
}

/** A media file (or a thumbnail of it, when a size is given). */
export function mediaUrl(source: string, opts: { width?: number; height?: number; mimetype?: string; animated?: boolean } = {}): Promise<string> {
	const dpr = Math.min(devicePixelRatio || 1, 2);
	const w = opts.width ? Math.round(opts.width * dpr) : undefined;
	const h = opts.height ? Math.round(opts.height * dpr) : undefined;
	const key = `${source}|${w ?? ''}x${h ?? ''}|${opts.animated ? 'a' : ''}`;
	return load(key, () => sdk.media({ source, width: w, height: h, animated: opts.animated }), opts.mimetype);
}

/** A square thumbnail of an mxc:// URL (avatars). */
export function avatarUrl(mxc: string, size: number): Promise<string> {
	const px = Math.round(size * Math.min(devicePixelRatio || 1, 2));
	// Servers keep a few standard sizes; ask for one so thumbnails are cached server-side.
	const bucket = px <= 32 ? 32 : px <= 64 ? 64 : px <= 96 ? 96 : px <= 128 ? 128 : 256;
	return load(`${mxc}|${bucket}`, () => sdk.mxcThumbnail({ mxc, size: bucket }), 'image/jpeg');
}

/** Save a media file to disk. */
export async function download(source: string, filename: string, mimetype?: string) {
	const url = await mediaUrl(source, { mimetype });
	const a = document.createElement('a');
	a.href = url;
	a.download = filename;
	a.click();
}
