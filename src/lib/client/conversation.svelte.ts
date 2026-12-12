import { untrack } from 'svelte';
import { sdk } from './bridge.ts';
import { emotes } from './emotes.svelte.ts';
import { TimelineView } from './timeline.svelte.ts';

// A room screen owns one live subscription, the history currently displayed,
// and at most one destination still loading. A failed or superseded jump
// leaves the visible subscription and its scroll anchor intact.
export class Conversation {
	readonly live: TimelineView;
	private window = $state.raw<TimelineView>();
	private loading = $state.raw<{ id: string; view: TimelineView }>();
	private serial = 0;
	private closed = false;
	private last?: string;
	focus = $state.raw<{ id: string; n: number }>();
	canSend = $state(true);
	get display() { return this.window ?? this.live; }

	constructor(readonly id: string, unavailable: () => void) {
		this.live = untrack(() => new TimelineView(id));
		$effect(() => {
			const next = this.loading;
			if (!next?.view.ready) return;
			untrack(() => {
				if (this.closed || this.loading !== next) return;
				this.loading = undefined;
				if (this.has(next.view, next.id)) this.show(next.view, next.id);
				else {
					next.view.destroy();
					unavailable();
				}
			});
		});
		$effect(() => {
			const item = this.live.items.at(-1);
			if (!item || item.id === this.last) return;
			if (this.last && item.kind === 'event' && item.isOwn && item.isLocal) untrack(() => this.present());
			this.last = item.id;
		});
		void sdk.permissions(id).then(({ canSend }) => { if (!this.closed) this.canSend = canSend; }).catch(() => {});
		void emotes.loadRoom(id);
	}

	private has(view: TimelineView, id: string) {
		return view.items.some((row) => row.kind === 'event' && row.eventId === id);
	}

	private show(view: TimelineView, id: string) {
		if (this.window !== view) this.window?.destroy();
		this.window = view === this.live ? undefined : view;
		this.focus = { id, n: ++this.serial };
	}

	jump(id: string) {
		if (this.closed || this.loading?.id === id) return;
		this.cancel();
		if (this.has(this.live, id)) this.show(this.live, id);
		else if (this.window && this.has(this.window, id)) this.show(this.window, id);
		else this.loading = { id, view: new TimelineView(this.id, 'at:' + id) };
	}

	private cancel() {
		this.loading?.view.destroy();
		this.loading = undefined;
	}

	present() {
		this.cancel();
		this.window?.destroy();
		this.window = undefined;
		this.focus = undefined;
	}

	destroy() {
		this.closed = true;
		this.present();
		this.live.destroy();
	}
}
