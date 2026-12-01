// Emoji data, loaded on first use (it's ~600 KB).

export interface Emoji {
	unicode: string;
	label: string;
	shortcodes: string[];
	group: number;
	tags: string[];
}

export const GROUPS = [
	{ id: 0, name: 'Smileys & emotion', icon: 'icon-[lucide--smile]' },
	{ id: 1, name: 'People & body', icon: 'icon-[lucide--hand]' },
	{ id: 3, name: 'Animals & nature', icon: 'icon-[lucide--leaf]' },
	{ id: 4, name: 'Food & drink', icon: 'icon-[lucide--utensils]' },
	{ id: 5, name: 'Travel & places', icon: 'icon-[lucide--car]' },
	{ id: 6, name: 'Activities', icon: 'icon-[lucide--trophy]' },
	{ id: 7, name: 'Objects', icon: 'icon-[lucide--lightbulb]' },
	{ id: 8, name: 'Symbols', icon: 'icon-[lucide--heart]' },
	{ id: 9, name: 'Flags', icon: 'icon-[lucide--flag]' }
];

let data: Promise<Emoji[]> | undefined;

// Emoji newer than this device's font draw as an empty box, or a joined sequence falls apart into
// its parts. Only the newest blocks and joined sequences can do that, so only those are drawn on
// a scratch canvas: in colour and one emoji wide, or left out.
let canvas: CanvasRenderingContext2D | null | undefined;
let unit = 0;
function drawable(u: string): boolean {
	const cp = u.codePointAt(0) ?? 0;
	if (cp < 0x1fa70 && !u.includes('\u200d')) return true;
	if (canvas === undefined) {
		canvas = typeof document === 'undefined' ? null : document.createElement('canvas').getContext('2d', { willReadFrequently: true });
		if (canvas) {
			canvas.canvas.width = canvas.canvas.height = 32;
			canvas.font = '24px "Apple Color Emoji","Segoe UI Emoji","Noto Color Emoji",sans-serif';
			canvas.textBaseline = 'top';
			unit = canvas.measureText('😀').width;
		}
	}
	if (!canvas) return true;
	if (canvas.measureText(u).width > unit * 1.4) return false;
	canvas.clearRect(0, 0, 32, 32);
	canvas.fillStyle = '#000';
	canvas.fillText(u, 0, 0);
	const px = canvas.getImageData(0, 0, 32, 32).data;
	for (let i = 0; i < px.length; i += 4) if (px[i + 3] > 0 && (px[i] !== px[i + 1] || px[i + 1] !== px[i + 2])) return true;
	return false;
}

export function loadEmoji(): Promise<Emoji[]> {
	data ??= Promise.all([import('emojibase-data/en/compact.json'), import('emojibase-data/en/shortcodes/github.json')]).then(
		([compact, codes]) => {
			const shortcodes = codes.default as Record<string, string | string[]>;
			return (compact.default as { hexcode: string; label: string; unicode: string; group?: number; tags?: string[] }[])
				.filter((e) => e.group !== undefined && e.group !== 2 && drawable(e.unicode))
				.map((e) => {
					const sc = shortcodes[e.hexcode];
					return {
						unicode: e.unicode,
						label: e.label,
						shortcodes: sc === undefined ? [] : Array.isArray(sc) ? sc : [sc],
						group: e.group!,
						tags: e.tags ?? []
					};
				});
		}
	);
	return data;
}

export function searchEmoji(all: Emoji[], query: string, limit = 64): Emoji[] {
	const q = query.toLowerCase().replace(/^:/, '');
	if (!q) return [];
	const starts: Emoji[] = [];
	const contains: Emoji[] = [];
	for (const e of all) {
		if (e.shortcodes.some((s) => s.startsWith(q)) || e.label.toLowerCase().startsWith(q)) starts.push(e);
		else if (e.shortcodes.some((s) => s.includes(q)) || e.label.toLowerCase().includes(q) || e.tags.some((t) => t.startsWith(q))) contains.push(e);
		if (starts.length >= limit) break;
	}
	return [...starts, ...contains].slice(0, limit);
}

const RECENT_KEY = 'emoji.recent';
export function recentEmoji(): string[] {
	try {
		return JSON.parse(localStorage.getItem(RECENT_KEY) ?? '[]');
	} catch {
		return [];
	}
}
export function useEmoji(e: string) {
	const list = [e, ...recentEmoji().filter((x) => x !== e)].slice(0, 24);
	try {
		localStorage.setItem(RECENT_KEY, JSON.stringify(list));
	} catch {}
}
