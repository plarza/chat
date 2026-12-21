// Your reactions: the four offered first wherever you react, in your order, then a + for any
// other. The first is what a double tap adds. Kept in account data, so the iPhone app offers the
// same four.

import { sdk } from './bridge.ts';
import { onForget } from './cache.ts';
import { toast } from './feedback.svelte.ts';

const REACTIONS_KEY = 'network.aza.chat.reactions';
const DEFAULT_REACTIONS = ['❤️', '👍', '😂', '😮'];
const REACTION_COUNT = 4;

/** Four distinct keys: what was saved (its first four, if it's from when there were six), topped up from the defaults if it's short. */
function normalise(list: unknown): string[] {
	const saved = Array.isArray(list) ? list.filter((k): k is string => typeof k === 'string' && k.length > 0) : [];
	const out = [...new Set(saved)].slice(0, REACTION_COUNT);
	for (const d of DEFAULT_REACTIONS) if (out.length < REACTION_COUNT && !out.includes(d)) out.push(d);
	return out;
}

class Reactions {
	list = $state.raw<string[]>(DEFAULT_REACTIONS);
	private pending?: string[];
	private snapshot = DEFAULT_REACTIONS;

	constructor() {
		onForget.add(() => {
			this.pending = undefined;
			this.snapshot = this.list = DEFAULT_REACTIONS;
		});
	}

	/** The double-tap reaction. */
	get first() {
		return this.list[0];
	}

	apply(keys: string[]) {
		this.snapshot = normalise(keys);
		if (!this.pending && this.snapshot.some((key, i) => this.list[i] !== key)) this.list = this.snapshot;
	}

	set(list: string[]) {
		const next = normalise(list);
		this.pending = next;
		this.list = next;
		void sdk.setAccountData({ type: REACTIONS_KEY, content: { reactions: next } }).then(
			() => { if (this.pending === next) this.pending = undefined; },
			(e) => {
				if (this.pending !== next) return;
				this.pending = undefined;
				this.list = this.snapshot;
				toast(e.message, 'danger');
			}
		);
	}

	/** Puts `key` in slot `i`; if it's already in another slot, the two swap. */
	replace(i: number, key: string) {
		if (!key || !this.list[i]) return;
		const next = [...this.list];
		const at = next.indexOf(key);
		if (at === i) return;
		if (at >= 0) next[at] = next[i];
		next[i] = key;
		this.set(next);
	}

	move(from: number, to: number) {
		if (from === to || !this.list[from] || !this.list[to]) return;
		const next = [...this.list];
		const [k] = next.splice(from, 1);
		next.splice(to, 0, k);
		this.set(next);
	}
}

export const reactions = new Reactions();
