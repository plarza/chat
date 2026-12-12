import type { MessageHit } from '#lib/protocol.ts';
import { sdk } from './bridge.ts';

// A query owns its visible prefix and its outstanding work. The first
// request is entirely local. Only the visible search asks for more history.
export class MessageSearch {
	hits = $state.raw<MessageHit[]>([]);
	status = $state<'waiting' | 'loading' | 'more' | 'done' | 'failed'>('waiting');
	private version = 0;
	private pending = false;
	private closed = false;

	constructor(readonly term: string, private readonly roomIds?: string[]) {}

	async load() {
		if (this.closed || this.status === 'loading' || this.status === 'done') return;
		const current = this.version;
		const showing = this.hits.length;
		const before = this.hits.at(-1)?.cursor;
		this.status = 'loading';
		try {
			while (current === this.version) {
				const page = await sdk.searchPage({
					term: this.term, roomIds: this.roomIds, before, showing, advance: this.pending
				});
				if (current !== this.version) return;
				this.pending = page.pending;
				// The order is provisional until the archive has filled its gaps.
				// Replace this prefix on every step. A cursor is safe only after that.
				if (page.hits.length || showing) this.hits = before ? this.hits.concat(page.hits) : page.hits;
				if (!page.pending || this.hits.length > showing) {
					this.status = page.more ? 'more' : 'done';
					return;
				}
			}
		} catch {
			if (current === this.version) this.status = 'failed';
		}
	}

	schedule() {
		this.closed = false;
		const timer = setTimeout(() => {
			if (this.status === 'waiting') void this.load();
		}, this.term.length < 3 ? 90 : 40);
		return () => {
			clearTimeout(timer);
			this.closed = true;
			this.version++;
			if (this.status === 'loading') this.status = 'waiting';
		};
	}
}
