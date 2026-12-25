import { untrack } from 'svelte';
import { sdk } from './bridge.ts';
import { emotes } from './emotes.svelte.ts';
import { TimelineView } from './timeline.svelte.ts';

/** A room's screen: its chat, all of it, and the message it was last asked to go to. */
export class Conversation {
	readonly live: TimelineView;
	private serial = 0;
	private closed = false;
	focus = $state.raw<{ id: string; n: number }>();
	canSend = $state(true);

	constructor(readonly id: string) {
		this.live = untrack(() => new TimelineView(id));
		void sdk.permissions(id).then(({ canSend }) => { if (!this.closed) this.canSend = canSend; }).catch(() => {});
		void emotes.loadRoom(id);
	}

	jump(id: string) {
		if (!this.closed) this.focus = { id, n: ++this.serial };
	}

	destroy() {
		this.closed = true;
		this.live.destroy();
	}
}
