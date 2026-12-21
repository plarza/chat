// Authenticated media: bytes come from the SDK (which also decrypts them) and become blob URLs.
// Never a bare <img src="mxc…">. Requests are deduplicated and the URLs kept in an LRU.

import { sdk } from './bridge.ts';
import { onForget } from './cache.ts';
import { toast } from './feedback.svelte.ts';

interface Entry {
	blob: Blob;
	url?: string;
	readers: number;
	cached: boolean;
}

// Decoded images are what costs memory; these are the encoded bytes behind them. Enough for a
// few hundred photos and every avatar on screen.
const MAX_BYTES = 96 * 1024 * 1024;
const cache = new Map<string, Entry>();
const inflight = new Map<string, Promise<Entry>>();
let total = 0;
let generation = 0;

onForget.add(() => {
	generation++;
	inflight.clear();
	for (const entry of cache.values()) {
		entry.cached = false;
		if (entry.url) URL.revokeObjectURL(entry.url);
		entry.url = undefined;
	}
	cache.clear();
	total = 0;
	avatarStore = undefined;
	stored = 0;
});

function touch(key: string, e: Entry) {
	cache.delete(key);
	cache.set(key, e);
}

function discard(key: string, entry: Entry) {
	entry.cached = false;
	if (entry.url && !entry.readers) {
		URL.revokeObjectURL(entry.url);
		entry.url = undefined;
	}
	cache.delete(key);
	total -= entry.blob.size;
}

function evict() {
	for (const [key, entry] of cache) {
		if (total <= MAX_BYTES) break;
		discard(key, entry);
	}
}

async function fetchEntry(key: string, fetcher: () => Promise<{ data: ArrayBuffer; mimetype?: string } | Blob>, mimetype?: string): Promise<Entry> {
	const hit = cache.get(key);
	if (hit) {
		touch(key, hit);
		return hit;
	}
	let p = inflight.get(key);
	if (!p) {
		const owner = generation;
		p = fetcher()
			.then((got) => {
				if (generation !== owner) throw new DOMException('Signed out', 'AbortError');
				const type = got instanceof Blob ? got.type : got.mimetype;
				const mime = !type || type === 'application/octet-stream' ? mimetype ?? type : type;
				const blob = got instanceof Blob ? got : new Blob([got.data], { type: mime });
				const entry = { blob, readers: 0, cached: blob.size <= MAX_BYTES };
				// A large movie must neither flush all avatars nor be revoked before playback.
				if (entry.cached) {
					cache.set(key, entry);
					total += blob.size;
					evict();
				}
				return entry;
			})
			.finally(() => {
				if (inflight.get(key) === p) inflight.delete(key);
			});
		inflight.set(key, p);
	}
	return p;
}

function urlOf(entry: Entry): string {
	if (!entry.url) {
		const url = (entry.url = URL.createObjectURL(entry.blob));
		// Oversized stills bypass the cache. Give the image time to consume the URL.
		if (!entry.cached && !entry.readers) setTimeout(() => {
			if (!entry.readers) URL.revokeObjectURL(url);
		}, 60_000);
	}
	return entry.url;
}

type MediaOpts = { width?: number; height?: number; mimetype?: string; animated?: boolean; reload?: boolean };

/** Encrypted and outgoing sources are decoded locally, at original size.
 * A supplied thumbnail has its own source and therefore its own cache key. */
export function originalOnly(source: string) {
	if (source?.[0] !== '{') return false;
	try {
		const record = JSON.parse(source);
		return 'file' in record || 'local' in record;
	} catch { return false; }
}

function mediaKey(source: string, opts: MediaOpts) {
	const dpr = Math.min(devicePixelRatio || 1, 2);
	const sized = opts.width && opts.height && !originalOnly(source);
	const w = sized ? Math.round(opts.width! * dpr) : undefined;
	const h = sized ? Math.round(opts.height! * dpr) : undefined;
	return { key: `${source}|${w ?? ''}x${h ?? ''}|${sized && opts.animated ? 'a' : ''}`, w, h };
}

/** A media file (or a thumbnail of it, when a size is given). */
function mediaEntry(source: string, opts: MediaOpts): Promise<Entry> {
	const { key, w, h } = mediaKey(source, opts);
	if (opts.reload) {
		const previous = cache.get(key);
		if (previous) discard(key, previous);
	}
	return fetchEntry(key, () => sdk.media({ source, width: w, height: h, animated: opts.animated, reload: opts.reload }), opts.mimetype);
}

export async function mediaUrl(source: string, opts: MediaOpts = {}): Promise<string> {
	return urlOf(await mediaEntry(source, opts));
}

/** Players own their URL until unmount, including across cache eviction and seeks. */
export async function mediaBlob(source: string, opts: MediaOpts = {}): Promise<Blob> {
	return (await mediaEntry(source, opts)).blob;
}

/** A picture and its lightbox share one URL. Eviction drops the cache's hold
 * immediately, but the URL remains valid until the last viewer closes. */
export async function retainMedia(source: string, opts: MediaOpts) {
	const entry = await mediaEntry(source, opts);
	entry.readers++;
	const url = urlOf(entry);
	let released = false;
	return {
		url, blob: entry.blob,
		release() {
			if (released) return;
			released = true;
			if (--entry.readers === 0 && !entry.cached) {
				URL.revokeObjectURL(url);
				entry.url = undefined;
			}
		}
	};
}

/** The media file's URL if it's already loaded: shown on the first frame, without a flash. */
export function mediaNow(source: string, opts: MediaOpts = {}): string | undefined {
	const { key } = mediaKey(source, opts);
	const hit = cache.get(key);
	if (hit) touch(key, hit);
	return hit && urlOf(hit);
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
	return hit && urlOf(hit);
}

/** A square thumbnail of an mxc:// URL (avatars). */
export function avatarUrl(mxc: string, size: number): Promise<string> {
	const owner = generation;
	const bucket = bucketOf(size);
	return fetchEntry(
		`${mxc}|${bucket}`,
		async () => {
			const store = await avatars();
			const url = `https://avatar.invalid/${bucket}/${encodeURIComponent(mxc)}`;
			const kept = await store?.match(url).catch(() => undefined);
			if (generation !== owner) throw new DOMException('Signed out', 'AbortError');
			if (kept) return kept.blob();
			const got = await sdk.mxcThumbnail({ mxc, size: bucket });
			if (store && generation === owner) {
				void store
					.put(url, new Response(got.data, { headers: { 'content-type': 'image/jpeg' } }))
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
	).then(urlOf);
}

/** Save a media file to disk. */
export async function download(source: string, filename: string, mimetype?: string) {
	const owner = generation;
	try {
		const blob = await mediaBlob(source, { mimetype });
		if (owner !== generation) return;
		const url = URL.createObjectURL(blob);
		setTimeout(() => URL.revokeObjectURL(url), 60_000);
		const a = document.createElement('a');
		a.href = url;
		a.download = filename;
		a.click();
	} catch (e) {
		if (owner === generation) toast(e instanceof Error && e.message ? e.message : 'Couldn’t download file', 'danger');
	}
}
