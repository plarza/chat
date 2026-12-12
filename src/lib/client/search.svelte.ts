import type { MessageHit } from '#lib/protocol.ts';
import { sdk } from './bridge.ts';

/** Each query owns its results. A reply to an old query can only update that old list. */
export class MessageSearch {
	hits = $state.raw<MessageHit[]>([]);
	status = $state<'waiting' | 'loading' | 'more' | 'done' | 'failed'>('waiting');

	constructor(readonly term: string, private readonly roomIds?: string[]) {}

	async load() {
		if (this.status === 'loading' || this.status === 'done') return;
		this.status = 'loading';
		try {
			const before = this.hits.at(-1)?.cursor;
			const page = await sdk.searchMessages({ term: this.term, roomIds: this.roomIds, before, showing: this.hits.length });
			this.hits = before ? this.hits.concat(page) : page;
			this.status = page.length ? 'more' : 'done';
		} catch {
			this.status = 'failed';
		}
	}

	/** Pressing Return can start the search before this delay expires. */
	schedule() {
		const timer = setTimeout(() => {
			if (this.status === 'waiting') void this.load();
		}, 200);
		return () => clearTimeout(timer);
	}
}
