// Per-conversation composer state: the reply or edit target and the text, one owner for each.
//
// What you're writing (`draft`) and a message you're editing (`editBody`) are kept apart: the box
// shows whichever is current (`text`), so starting an edit never overwrites your draft, and
// finishing or cancelling it brings the draft back as you left it.

import type { TContent, TEvent, TItem } from '#lib/protocol.ts';
import { onForget } from './cache.ts';
import type { Pending } from './attachments.ts';

/** What a message says in words, if anything: its text, or the caption on its photo or file. */
export const wordsOf = (c: TContent): string | undefined => (c.type === 'text' ? c.body : c.type === 'media' && c.caption ? c.caption : undefined);

/** Yours, and with words to change. */
export const canEdit = (e: TEvent): boolean => e.isOwn && e.editable && wordsOf(e.content) !== undefined;

export function lastEditable(items?: readonly TItem[]) {
	return items?.findLast((item): item is TEvent => item.kind === 'event' && canEdit(item));
}

class ComposerState {
	active = true;
	// Enqueue at submit time, before any preparation awaits. The SDK then owns delivery.
	private tail = Promise.resolve();
	preparing = $state('');
	enqueue(job: () => Promise<void>) {
		const next = this.tail.then(job);
		this.tail = next.catch(() => {});
		return next;
	}

	replyTo = $state<TEvent | undefined>();
	editing = $state<TEvent | undefined>();
	/** The message you're writing. */
	draft = $state('');
	/** Photos and files that go with it: the first carries the text as its caption. */
	files = $state.raw<Pending[]>([]);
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
		const words = wordsOf(e.content);
		if (words === undefined) return;
		this.replyTo = undefined;
		this.editing = e;
		this.editBody = words;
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
onForget.add(() => {
	for (const state of states.values()) {
		state.active = false;
		for (const file of state.files) if (file.preview) URL.revokeObjectURL(file.preview);
		state.files = [];
		state.draft = '';
		state.reset();
	}
	states.clear();
});

export function composerFor(roomId: string, threadRoot?: string): ComposerState {
	const key = threadRoot ? `${roomId}|${threadRoot}` : roomId;
	let s = states.get(key);
	if (!s) states.set(key, (s = new ComposerState()));
	return s;
}
