// Per-conversation composer state: the reply/edit target and the draft text.

import type { TEvent } from '#lib/protocol.ts';

export class ComposerState {
	replyTo = $state<TEvent | undefined>();
	editing = $state<TEvent | undefined>();
	draft = $state('');
	/** Bumped to ask the composer to take focus. */
	focus = $state(0);

	reply(e: TEvent) {
		this.editing = undefined;
		this.replyTo = e;
		this.focus++;
	}
	edit(e: TEvent) {
		this.replyTo = undefined;
		this.editing = e;
		this.focus++;
	}
	/** A mention for the composer to insert at the cursor. */
	pendingMention = $state<{ userId: string; name: string }>();
	mention(userId: string, name: string) {
		this.pendingMention = { userId, name };
		this.focus++;
	}
	reset() {
		this.replyTo = undefined;
		this.editing = undefined;
	}
}

const states = new Map<string, ComposerState>();

export function composerFor(roomId: string, threadRoot?: string): ComposerState {
	const key = threadRoot ? `${roomId}|${threadRoot}` : roomId;
	let s = states.get(key);
	if (!s) states.set(key, (s = new ComposerState()));
	return s;
}
