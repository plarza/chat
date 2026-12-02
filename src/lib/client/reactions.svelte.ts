// Your reactions: the four offered first wherever you react, in your order, then a + for any
// other. The first is what a double tap adds. Kept in account data, so the iPhone app offers the
// same four.

import { sdk } from './bridge.ts';

export const REACTIONS_KEY = 'network.aza.chat.reactions';
export const DEFAULT_REACTIONS = ['❤️', '👍', '😂', '😮'];
export const REACTION_COUNT = 4;

/** Four distinct keys: what was saved (its first four, if it's from when there were six), topped up from the defaults if it's short. */
function normalise(list: unknown): string[] {
	const saved = Array.isArray(list) ? list.filter((k): k is string => typeof k === 'string' && k.length > 0) : [];
	const out = [...new Set(saved)].slice(0, REACTION_COUNT);
	for (const d of DEFAULT_REACTIONS) if (out.length < REACTION_COUNT && !out.includes(d)) out.push(d);
	return out;
}

class Reactions {
	list = $state.raw<string[]>(DEFAULT_REACTIONS);
	private loaded = false;

	/** The double-tap reaction. */
	get first() {
		return this.list[0];
	}

	load() {
		if (this.loaded) return;
		this.loaded = true;
		sdk.getAccountData(REACTIONS_KEY).then(
			(d) => (this.list = normalise((d as { reactions?: unknown } | undefined)?.reactions)),
			() => (this.loaded = false)
		);
	}

	set(list: string[]) {
		const before = this.list;
		this.list = normalise(list);
		sdk.setAccountData({ type: REACTIONS_KEY, content: { reactions: this.list } }).catch((e) => {
			this.list = before;
			console.warn('[reactions] saving failed', e);
		});
	}

	/** Puts `key` in slot `i`; if it's already in another slot, the two swap. */
	replace(i: number, key: string) {
		const next = [...this.list];
		const at = next.indexOf(key);
		if (at === i) return;
		if (at >= 0) next[at] = next[i];
		next[i] = key;
		this.set(next);
	}

	move(from: number, to: number) {
		if (from === to) return;
		const next = [...this.list];
		const [k] = next.splice(from, 1);
		next.splice(to, 0, k);
		this.set(next);
	}
}

export const reactions = new Reactions();
