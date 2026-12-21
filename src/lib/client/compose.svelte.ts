import type { TContent, TEvent, TItem } from '#lib/protocol.ts';
import { onForget, tabDraft } from './cache.ts';
import type { Pending } from './attachments.ts';

/** What a message says in words, if anything: its text, or the caption on its photo or file. */
export const wordsOf = (c: TContent): string | undefined =>
	c.type === 'text' ? c.body : c.type === 'media' && c.caption ? c.caption : undefined;

/** Yours, and with words to change. */
export const canEdit = (e: TEvent): boolean => e.isOwn && e.editable && wordsOf(e.content) !== undefined;

export function lastEditable(items?: readonly TItem[]) {
	return items?.findLast((item): item is TEvent => item.kind === 'event' && canEdit(item));
}

// The selected identity must survive a component remount. Two users can have
// the same display name and two packs can share an emoji shortcode.
class Annotations {
	mentions = new Map<string, string>();
	emotes = new Map<string, string>();

	recover(earlier: Annotations) {
		for (const [key, value] of earlier.mentions) if (!this.mentions.has(key)) this.mentions.set(key, value);
		for (const [key, value] of earlier.emotes) if (!this.emotes.has(key)) this.emotes.set(key, value);
	}
}

type Target = { kind: 'reply'; item: TEvent } | { kind: 'edit'; item: TEvent; annotations: Annotations };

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

	private target = $state.raw<Target>();
	private editBody = $state('');
	private draftAnnotations = new Annotations();
	private body = $state('');
	private readonly save: ReturnType<typeof tabDraft>;

	constructor(key: string) {
		this.save = tabDraft(key, ({ body, mentions, emotes }) => {
			this.draftAnnotations.mentions = new Map(mentions);
			this.draftAnnotations.emotes = new Map(emotes);
			this.body = body;
		});
	}

	get draft() { return this.body; }
	set draft(body: string) {
		this.body = body;
		this.save(body && this.active ? () => ({
			body, mentions: [...this.draftAnnotations.mentions], emotes: [...this.draftAnnotations.emotes]
		}) : undefined);
	}

	files = $state.raw<Pending[]>([]);
	requestFocus = $state(false);
	pendingMention = $state<{ userId: string; name: string }>();

	get replyTo() {
		return this.target?.kind === 'reply' ? this.target.item : undefined;
	}
	get editing() {
		return this.target?.kind === 'edit' ? this.target.item : undefined;
	}
	get annotations() {
		return this.target?.kind === 'edit' ? this.target.annotations : this.draftAnnotations;
	}
	get text() {
		return this.editing ? this.editBody : this.draft;
	}
	set text(v: string) {
		if (this.editing) this.editBody = v;
		else this.draft = v;
	}

	reply(item: TEvent) {
		this.editBody = '';
		this.target = { kind: 'reply', item };
		this.requestFocus = true;
	}

	edit(item: TEvent) {
		const words = wordsOf(item.content);
		if (words === undefined) return;
		const annotations = new Annotations();
		const c = item.content;
		const html = c.type === 'text' ? c.html : c.type === 'media' ? c.captionHtml : undefined;
		if (html) {
			const doc = new DOMParser().parseFromString(html, 'text/html');
			for (const image of doc.querySelectorAll('img[data-mx-emoticon]')) {
				const url = image.getAttribute('src');
				const code = image.getAttribute('alt')?.replace(/^:|:$/g, '');
				if (code && url?.startsWith('mxc://')) annotations.emotes.set(code, url);
			}
		}
		this.target = { kind: 'edit', item, annotations };
		this.editBody = words;
		this.requestFocus = true;
	}

	mention(userId: string, name: string) {
		this.pendingMention = { userId, name };
		this.requestFocus = true;
	}

	reset() {
		this.target = undefined;
		this.editBody = '';
	}

	// Capture submission state before the first await. A failure always returns
	// to its original conversation, even when its view has been destroyed.
	take() {
		const target = this.target;
		const originalDraft = this.draft,
			originalFiles = this.files;
		const annotations = this.annotations;
		const files = this.editing ? [] : this.files;
		if (!this.editing) {
			this.draft = '';
			this.files = [];
			this.draftAnnotations = new Annotations();
		}
		this.reset();
		return {
			files,
			restore: (text: string, remaining: Pending[]) => {
				if (!this.active) return;
				if (
					target?.kind === 'edit' &&
					!this.target &&
					this.draft === originalDraft &&
					this.files === originalFiles
				) {
					this.target = target;
					this.editBody = text;
					return;
				}
				if (text) {
					this.draft = this.draft ? text + '\n' + this.draft : text;
					this.draftAnnotations.recover(annotations);
				}
				if (remaining.length) this.files = [...remaining, ...this.files];
				if (target?.kind === 'reply' && !this.target && remaining.length === files.length) this.target = target;
			}
		};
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
	const key = JSON.stringify([roomId, threadRoot]);
	let s = states.get(key);
	if (!s) states.set(key, (s = new ComposerState(key)));
	return s;
}
