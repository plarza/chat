// A found message's words, ready to show: from a little before the first match when it's far in,
// with the matches marked, and its custom emoji drawn as themselves rather than their :shortcode:.

export interface Piece {
	text: string;
	hit?: boolean;
	/** A custom emoji's picture. */
	mxc?: string;
}

/** The custom emoji a message's HTML draws: shortcode (":box:") to mxc. */
export function emotesIn(html?: string): Record<string, string> | undefined {
	if (!html?.includes('data-mx-emoticon')) return undefined;
	const out: Record<string, string> = {};
	for (const tag of html.match(/<img\b[^>]*data-mx-emoticon[^>]*>/g) ?? []) {
		const src = /\bsrc="(mxc:\/\/[^"]+)"/.exec(tag)?.[1],
			alt = /\balt="(:[^"]+:)"/.exec(tag)?.[1];
		if (src && alt) out[alt] = src;
	}
	return Object.keys(out).length ? out : undefined;
}

const escape = (w: string) => w.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
const HELD = '￼';

/** `text` in pieces for `q`; `around` starts it shortly before the first match when that's far in. */
export function pieces(text: string, q: string, emotes?: Record<string, string>, around = false): Piece[] {
	// Each shortcode is held out of the matching as one placeholder, then put back as its picture.
	const codes = Object.keys(emotes ?? {});
	const held: string[] = [];
	let flat = text.replace(/\s+/g, ' ');
	if (codes.length) flat = flat.replace(new RegExp(codes.map(escape).join('|'), 'g'), (c) => (held.push(c), HELD));
	const words = q.split(/\s+/).filter(Boolean);
	let from = 0;
	if (around && words.length) {
		const first = flat.toLowerCase().indexOf(words[0].toLowerCase());
		if (first > 40) from = flat.lastIndexOf(' ', first - 20) + 1;
	}
	// Emoji that fell before the start aren't shown.
	let n = flat.slice(0, from).split(HELD).length - 1;
	const shown = (from > 0 ? '…' : '') + flat.slice(from);
	const marked: Piece[] = words.length
		? shown
				.split(new RegExp(`(${words.map(escape).join('|')})`, 'gi'))
				.map((t, i) => ({ text: t, hit: i % 2 === 1 }))
				.filter((p) => p.text)
		: [{ text: shown }];
	return marked.flatMap((p) =>
		p.text
			.split(new RegExp(`(${HELD})`))
			.filter(Boolean)
			.map((t) => {
				if (t !== HELD) return { text: t, hit: p.hit };
				const code = held[n++];
				return { text: code, mxc: emotes![code] };
			})
	);
}
