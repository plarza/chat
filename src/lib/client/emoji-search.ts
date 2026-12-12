// Emoji search, as aza/spotlight's: by name and keyword, forgiving of typos, and by meaning.
// ios/Chat/UI/EmojiSearch.swift is the same search, line for line, so both find the same emoji.
//
// - Each emoji is matched by its name (most), its shortcodes and its keywords, the way Spotlight
//   matches names: the whole name, its start, a word's start, initials, anywhere, then the letters
//   in order with gaps. A keyword or shortcode that is exactly what was typed counts nearly as much
//   as the name ("lol" is 😆 before it's 🍭 lollipop).
// - A word nothing knows is corrected first, to the nearest word that is known ("quriky" is
//   "quirky").
// - And by meaning: static/emoji-meaning.json (scripts/emoji-meaning.swift, from the English word
//   vectors macOS ships) says which emoji words each word is near, so "quirky" finds 🤪 and 😜
//   though neither has "quirky" among its keywords.
// - Of matches about as good, the more commonly used comes first (Unicode's ranking), and the ones
//   you use most come first among good matches.

/** How well typed text matches a name, from 0 (not at all) to 1 (exactly). */
export namespace Fuzzy {
	export interface Name {
		text: string;
		folded: string;
		/** Where each word starts. */
		starts: number[];
	}

	const alnum = (c: string) => /[\p{L}\p{N}]/u.test(c);
	export const fold = (s: string) => s.normalize('NFD').replace(/\p{M}/gu, '').toLowerCase();

	export function name(text: string): Name {
		const folded = fold(text);
		const starts: number[] = [];
		let previous = ' ';
		for (let i = 0; i < folded.length; i++) {
			const c = folded[i];
			// A word starts after a separator, or at a capital after a lowercase letter.
			const upper = text[i] >= 'A' && text[i] <= 'Z';
			const prevLower = i > 0 && text[i - 1] >= 'a' && text[i - 1] <= 'z';
			if (alnum(c) && (!alnum(previous) || (upper && prevLower))) starts.push(i);
			previous = c;
		}
		return { text, folded, starts };
	}

	export function score(q: string, n: Name): number {
		const s = n.folded;
		if (!q || q.length > s.length) return 0;
		if (q === s) return 1;
		if (s.startsWith(q)) return 0.92 - (0.1 * (s.length - q.length)) / s.length;
		// At the start of a word.
		for (let i = 1; i < n.starts.length; i++) {
			const start = n.starts[i];
			if (start + q.length <= s.length && s.startsWith(q, start)) return 0.8 - (0.1 * start) / s.length;
		}
		// The initials, possibly followed by more of the last word.
		if (q.length >= 2 && n.starts.length >= 2 && initials(q, n)) return 0.75;
		// Anywhere.
		const found = s.indexOf(q);
		if (found >= 0) return 0.6 - (0.1 * found) / s.length;
		// In order, with gaps: only for a query long enough to mean it.
		return q.length >= 4 ? scattered(q, n) : 0;
	}

	function initials(q: string, n: Name): boolean {
		const s = n.folded;
		let qi = 0;
		for (let wi = 0; qi < q.length && wi < n.starts.length; wi++) {
			if (s[n.starts[wi]] !== q[qi]) return false;
			qi++;
			// The last word may be spelled out further.
			if (wi === n.starts.length - 1) for (let p = n.starts[wi] + 1; qi < q.length && p < s.length && s[p] === q[qi]; p++) qi++;
		}
		return qi === q.length;
	}

	function scattered(q: string, n: Name): number {
		const s = n.folded;
		let qi = 0, gaps = 0, last = -1, atStart = 0, word = 0;
		for (let i = 0; i < s.length && qi < q.length; i++) {
			if (s[i] !== q[qi]) continue;
			if (last >= 0 && i !== last + 1) gaps++;
			while (word < n.starts.length && n.starts[word] < i) word++;
			if (word < n.starts.length && n.starts[word] === i) atStart++;
			last = i;
			qi++;
		}
		if (qi < q.length) return 0;
		return 0.2 + 0.2 * (1 - gaps / q.length) + (0.1 * atStart) / q.length;
	}
}

const STOP = new Set(['with', 'and', 'the', 'for', 'of', 'on', 'in', 'a', 'an', 'to', 'emoji', 'emojis']);
/** The words of a name or a search, as the meaning table has them. */
const wordsOf = (text: string) =>
	Fuzzy.fold(text)
		.split(/[^\p{L}]+/u)
		.filter((w) => w && !STOP.has(w));

/** static/emoji-meaning.json: the emoji words, and for each word near any of them, which (by index) and how near (hundredths). */
export interface Meaning {
	words: string[];
	near: Record<string, number[]>;
	/** How commonly each is used: Unicode's rows by median frequency, 0 the most (only those above the median are listed). */
	rows?: Record<string, number>;
}

/** A little for how commonly an emoji is used, so of matches about as good the common one is first: at most 0.08, for the top row. */
const commonness = (row: number | undefined) => 0.08 * Math.max(0, 1 - (row ?? 11) / 11);

interface Searchable {
	unicode: string;
	label: string;
	shortcodes: string[];
	tags: string[];
}

/** Each emoji's names, prepared once: its name first, then its shortcodes and keywords. */
interface Prepared {
	names: Fuzzy.Name[];
	lastWord: string;
	labelWords: string[];
	/** Its words, as indexes into the meaning table's. */
	words: number[];
	common: number;
}

/** Every distinct word distance is through two edits (one for short words): a typo's reach. */
function edits(a: string, b: string, max: number): number {
	if (Math.abs(a.length - b.length) > max) return max + 1;
	let prev = Array.from({ length: b.length + 1 }, (_, j) => j);
	let prev2: number[] = [];
	for (let i = 1; i <= a.length; i++) {
		const row = [i];
		let low = i;
		for (let j = 1; j <= b.length; j++) {
			const cost = a[i - 1] === b[j - 1] ? 0 : 1;
			let v = Math.min(prev[j] + 1, row[j - 1] + 1, prev[j - 1] + cost);
			// Two letters swapped is one typo.
			if (i > 1 && j > 1 && a[i - 1] === b[j - 2] && a[i - 2] === b[j - 1]) v = Math.min(v, prev2[j - 2] + 1);
			row.push(v);
			low = Math.min(low, v);
		}
		if (low > max) return max + 1;
		prev2 = prev;
		prev = row;
	}
	return prev[b.length];
}

export class EmojiSearch<E extends Searchable> {
	private prepared: Prepared[];
	private index = new Map<string, number>();
	/** Every word anything here knows: the emoji's own and those near them. */
	private known: Set<string>;
	/** The same, in order: a typo goes to the first that's one letter off, so the iPhone's goes to the same one. */
	private knownList: string[];

	constructor(
		private all: E[],
		private meaning: Meaning | undefined
	) {
		meaning?.words.forEach((w, i) => this.index.set(w, i));
		const known = new Set<string>(Object.keys(meaning?.near ?? {}));
		for (const w of meaning?.words ?? []) known.add(w);
		this.prepared = all.map((e) => {
			// A flag by its country: "flag: Ireland" by its initials and the rest was "fire".
			const label = e.label.startsWith('flag: ') ? e.label.slice(6) : e.label;
			const names = [label, ...e.shortcodes.map((s) => s.replaceAll('_', ' ')), ...e.tags];
			for (const n of names) for (const w of wordsOf(n)) known.add(w);
			const words = [...new Set(wordsOf(`${label} ${e.tags.join(' ')}`).filter((w) => w.length >= 3))]
				.map((w) => this.index.get(w))
				.filter((i): i is number => i !== undefined);
			const labelWords = Fuzzy.fold(label).split(' ');
			const common = commonness(meaning?.rows?.[e.unicode.replaceAll('\ufe0f', '')]);
			return { names: names.map(Fuzzy.name), lastWord: labelWords.at(-1) ?? '', labelWords, words, common };
		});
		this.known = known;
		this.knownList = [...known].sort();
	}

	/** A word nothing knows, as the nearest one that's known (one typo, or two in a longer word). */
	private corrected(word: string): string {
		if (word.length < 3 || this.known.has(word)) return word;
		const max = word.length >= 6 ? 2 : 1;
		let best = word;
		let bestEdits = max + 1;
		let bestShared = -1;
		// Of words as near, the one that starts most like it ("usa" is "us", not Ukraine's "ua").
		const shared = (k: string) => {
			let n = 0;
			while (n < k.length && n < word.length && k[n] === word[n]) n++;
			return n;
		};
		for (const k of this.knownList) {
			if (k[0] !== word[0] && max === 1) continue;
			const d = edits(word, k, Math.min(max, bestEdits));
			if (d < bestEdits || (d === bestEdits && d <= max && shared(k) > bestShared)) {
				bestEdits = d;
				best = k;
				bestShared = shared(k);
			}
		}
		return best;
	}

	/** How close in meaning each emoji is to the words typed, on a name match's scale (at most 0.75, so a real match stays ahead). */
	private meaningScores(words: string[]): Map<number, number> {
		const out = new Map<number, number>();
		const m = this.meaning;
		if (!m) return out;
		// For each word typed, how near each emoji word is (in the vectors' units).
		const rows = words
			.filter((w) => w.length >= 3)
			.map((w) => {
				const row = new Map<number, number>();
				const own = this.index.get(w);
				if (own !== undefined) row.set(own, 0);
				const near = m.near[w] ?? [];
				for (let i = 0; i < near.length; i += 2) if (!row.has(near[i])) row.set(near[i], near[i + 1] / 100);
				return row;
			})
			.filter((row) => row.size);
		if (!rows.length) return out;
		this.prepared.forEach((p, i) => {
			if (!p.words.length) return;
			// Every word typed should be near one of the emoji's words.
			let total = 0;
			for (const row of rows) {
				let nearest = 2;
				for (const w of p.words) nearest = Math.min(nearest, row.get(w) ?? 2);
				total += nearest;
			}
			const distance = total / rows.length;
			// About 0.6 is a near synonym, 1.05 barely related: only the near ones count ("fire" was
			// a jellyfish, by way of "burn", and a bomb, by "explosion").
			if (distance < 0.9) out.set(i, 0.75 - Math.max(0, distance - 0.6) * 0.6);
		});
		return out;
	}

	/** Best matches first. `uses`: how often you've picked each, which lifts it a little. */
	search(text: string, uses: (e: E) => number = () => 0, limit = 120, include?: (e: E) => boolean): E[] {
		let typed = Fuzzy.fold(text.replaceAll(':', '').trim());
		if (!typed || limit <= 0) return [];
		const words = wordsOf(typed);
		const corrected = words.map((w) => this.corrected(w));
		if (corrected.join(' ') !== words.join(' ')) typed = corrected.join(' ');
		const meaning = this.meaningScores(corrected);
		const scored: [E, number][] = [];
		this.prepared.forEach((p, i) => {
			// The name counts most, above all when it ends in the word typed ("red heart" for
			// "heart"); shortcodes and keywords count less, and only when they match well.
			let best = Fuzzy.score(typed, p.names[0]) * 1.1;
			if (p.lastWord === typed) best += 0.15;
			// A whole word of the name ("party" in "party popper") is as good as a keyword that is it.
			else if (p.labelWords.includes(typed)) best = Math.max(best, 0.95);
			for (let j = 1; j < p.names.length; j++) {
				const n = p.names[j];
				if (best >= 0.95) break;
				const s = Fuzzy.score(typed, n);
				// One that is exactly what was typed says what the emoji is for ("lol" on 😆): ahead
				// of a name that only starts with it (🍭 lollipop), behind one that is it.
				if (s === 1) best = Math.max(best, 0.95);
				else if (s >= 0.6) best = Math.max(best, Math.min(s, 0.85));
			}
			const close = meaning.get(i);
			if (close !== undefined) best = Math.max(best, close);
			if (best >= 0.5) scored.push([this.all[i], best + p.common + Math.min(0.3, uses(this.all[i]) * 0.03)]);
		});
		const result: E[] = [];
		for (const [e] of scored.sort((a, b) => b[1] - a[1])) {
			if (!include || include(e)) result.push(e);
			if (result.length === limit) break;
		}
		return result;
	}
}
