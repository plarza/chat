// A found message's words, ready to show: from a little before the first match when it's far in,
// with the matches marked, and its custom emoji drawn as themselves rather than their :shortcode:.

interface Piece {
	text: string;
	hit?: boolean;
	/** A custom emoji's picture. */
	mxc?: string;
}

const escape = (w: string) => w.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');

/** Match the index's accent-insensitive words while keeping the original accents on screen. */
export function pieces(text: string, q: string, emotes?: Record<string, string>, around = false): Piece[] {
	const flat = text.replace(/\s+/g, ' ').normalize('NFD');
	const words = q.normalize('NFD').replace(/\p{M}/gu, '').split(/\s+/).filter(Boolean);
	const patterns = words.map((w) => Array.from(w, (c) => escape(c) + '\\p{M}*').join(''));
	const match = patterns.length ? new RegExp(`(${patterns.join('|')})`, 'iu') : undefined;
	const first = around && match ? flat.search(match) : -1;
	const from = first > 40 ? flat.lastIndexOf(' ', first - 20) + 1 : 0;
	const shown = (from ? '…' : '') + flat.slice(from);
	const codes = Object.keys(emotes ?? {}).filter(Boolean);
	// Split out exact emoji codes first, so searching for 'box' can't break ':box:'.
	const chunks = codes.length ? shown.split(new RegExp(`(${codes.map((c) => escape(c.normalize('NFD'))).join('|')})`, 'u')) : [shown];
	return chunks.flatMap((chunk, i): Piece[] => {
		if (i % 2) {
			const code = chunk.normalize('NFC');
			return [{ text: code, mxc: emotes?.[code] }];
		}
		return (match ? chunk.split(match) : [chunk])
			.map((t, j) => ({ text: t.normalize('NFC'), hit: j % 2 === 1 }))
			.filter((part) => part.text);
	});
}
