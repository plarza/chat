// Per-conversation composer state: the reply or edit target and the text, one owner for each.
//
// What you're writing (`draft`) and a message you're editing (`editBody`) are kept apart: the box
// shows whichever is current (`text`), so starting an edit never overwrites your draft, and
// finishing or cancelling it brings the draft back as you left it.

import type { TEvent } from '#lib/protocol.ts';

export class ComposerState {
	replyTo = $state<TEvent | undefined>();
	editing = $state<TEvent | undefined>();
	/** The message you're writing. */
	draft = $state('');
	/** The message you're editing, while you are. */
	editBody = $state('');
	/** Bumped to ask the composer to take focus. */
	focus = $state(0);

	/** What the box shows and edits. */
	get text() {
		return this.editing ? this.editBody : this.draft;
	}
	set text(v: string) {
		if (this.editing) this.editBody = v;
		else this.draft = v;
	}

	reply(e: TEvent) {
		this.stopEditing();
		this.replyTo = e;
		this.focus++;
	}
	edit(e: TEvent) {
		if (e.content.type !== 'text') return;
		this.replyTo = undefined;
		this.editing = e;
		this.editBody = e.content.body;
		this.focus++;
	}
	/** A mention for the composer to insert at the cursor. */
	pendingMention = $state<{ userId: string; name: string }>();
	mention(userId: string, name: string) {
		this.pendingMention = { userId, name };
		this.focus++;
	}
	stopEditing() {
		this.editing = undefined;
		this.editBody = '';
	}
	/** No reply or edit: back to your draft. */
	reset() {
		this.replyTo = undefined;
		this.stopEditing();
	}
}

const states = new Map<string, ComposerState>();

export function composerFor(roomId: string, threadRoot?: string): ComposerState {
	const key = threadRoot ? `${roomId}|${threadRoot}` : roomId;
	let s = states.get(key);
	if (!s) states.set(key, (s = new ComposerState()));
	return s;
}
