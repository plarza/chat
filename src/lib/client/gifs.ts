// GIF search: Discord's own picker endpoints, which serve Klipy's library. They need no account
// and answer any origin, so each device asks discord.com directly.
//
// - `trending`: the category tiles and one GIF for the Trending tile.
// - `trending-gifs`: what's trending.
// - `search`: up to 100 results for a query; there are no further pages.

import type { OutgoingAttachment } from '#lib/protocol.ts';

const API = 'https://discord.com/api/v9/gifs';
/** Results asked for at a time (Discord takes 20 to 100). */
export const LIMIT = 64;
/** Typing pauses this long before a search goes out. */
export const DEBOUNCE_MS = 256;

export interface Gif {
	id: string;
	title: string;
	/** Its page on klipy.com. */
	url: string;
	/** Animated WebP: shown in the picker and sent. */
	webp: string;
	width: number;
	height: number;
}

export interface Category {
	name: string;
	/** A moving preview for the tile. */
	src: string;
}

interface Raw {
	id: string;
	title?: string;
	url: string;
	gif_src: string;
	width: number;
	height: number;
}

const locale = () => navigator.language || 'en-US';

async function get<T>(path: string, query: Record<string, string | number>, signal?: AbortSignal): Promise<T> {
	const params = new URLSearchParams({ locale: locale(), media_format: 'webp', ...Object.fromEntries(Object.entries(query).map(([k, v]) => [k, String(v)])) });
	const res = await fetch(`${API}/${path}?${params}`, { signal, credentials: 'omit', referrerPolicy: 'no-referrer' });
	if (!res.ok) throw new Error(`GIF search failed (${res.status})`);
	return res.json();
}

const gif = (r: Raw): Gif => ({ id: r.id, title: r.title || r.id, url: r.url, webp: r.gif_src, width: r.width || 1, height: r.height || 1 });

export async function trending(signal?: AbortSignal): Promise<{ categories: Category[]; preview?: Gif }> {
	const d = await get<{ categories: Category[]; gifs: Raw[] }>('trending', {}, signal);
	return { categories: d.categories ?? [], preview: d.gifs?.[0] && gif(d.gifs[0]) };
}

export async function trendingGifs(signal?: AbortSignal): Promise<Gif[]> {
	return (await get<Raw[]>('trending-gifs', { limit: LIMIT }, signal)).map(gif);
}

export async function search(q: string, signal?: AbortSignal): Promise<Gif[]> {
	return (await get<Raw[]>('search', { q, limit: LIMIT }, signal)).map(gif);
}

/** Two columns, each GIF under the shorter one, in order: Discord's layout. */
export function columns<T extends { width: number; height: number }>(items: T[], count = 2): T[][] {
	const cols: T[][] = Array.from({ length: count }, () => []);
	const heights = new Array(count).fill(0);
	for (const item of items) {
		const i = heights.indexOf(Math.min(...heights));
		cols[i].push(item);
		heights[i] += item.height / item.width;
	}
	return cols;
}

/** A file name from its title: what Matrix clients show, and what search finds it by. */
export function filename(g: Gif) {
	const base = g.title.replace(/[\\/:*?"<>|\u0000-\u001f]+/g, ' ').replace(/\s+/g, ' ').trim().slice(0, 96) || g.id;
	return `${base}.webp`;
}

/** The picked GIF, downloaded, as an animated image message. */
export async function attachment(g: Gif, target: Pick<OutgoingAttachment, 'roomId' | 'threadRoot' | 'replyTo'>): Promise<OutgoingAttachment> {
	const res = await fetch(g.webp, { credentials: 'omit', referrerPolicy: 'no-referrer' });
	if (!res.ok) throw new Error(`Couldn’t download the GIF (${res.status})`);
	const data = await res.arrayBuffer();
	return {
		...target,
		localId: crypto.randomUUID(),
		filename: filename(g),
		mimetype: res.headers.get('content-type')?.split(';')[0] || 'image/webp',
		data,
		kind: 'image',
		width: g.width,
		height: g.height,
		animated: true
	};
}
