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
	{ id: 4, name: 'Food & drink', icon: 'icon-[lucide--apple]' },
	{ id: 5, name: 'Travel & places', icon: 'icon-[lucide--car]' },
	{ id: 6, name: 'Activities', icon: 'icon-[lucide--trophy]' },
	{ id: 7, name: 'Objects', icon: 'icon-[lucide--lightbulb]' },
	{ id: 8, name: 'Symbols', icon: 'icon-[lucide--heart]' },
	{ id: 9, name: 'Flags', icon: 'icon-[lucide--flag]' }
];

let data: Promise<Emoji[]> | undefined;

export function loadEmoji(): Promise<Emoji[]> {
	data ??= Promise.all([import('emojibase-data/en/compact.json'), import('emojibase-data/en/shortcodes/github.json')]).then(
		([compact, codes]) => {
			const shortcodes = codes.default as Record<string, string | string[]>;
			return (compact.default as { hexcode: string; label: string; unicode: string; group?: number; tags?: string[] }[])
				.filter((e) => e.group !== undefined && e.group !== 2)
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
