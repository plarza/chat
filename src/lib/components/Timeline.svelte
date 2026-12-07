<script lang="ts">
	import { layout, prefs } from '#lib/client/prefs.svelte.ts';
	import { vanish } from '#lib/client/motion.ts';
	import { toast } from './Toast.svelte';
	import type { Snippet } from 'svelte';
	import type { TEvent, TItem } from '#lib/protocol.ts';
	import { sdk, subscribe } from '#lib/client/bridge.ts';
	import { day, time } from '#lib/client/format.ts';
	import { rooms, shortName, type TimelineView } from '#lib/client/state.svelte.ts';
	import Message from './Message.svelte';
	import { people } from '#lib/client/people.svelte.ts';
	import { untrack } from 'svelte';
	import { burst, messageGestures } from '#lib/client/gestures.ts';
	import { haptic, touch } from '#lib/client/device.ts';
	import { canEdit, composerFor } from '#lib/client/compose.svelte.ts';
	import { isMac, shortcuts } from '#lib/client/shortcuts.svelte.ts';
	import { openMessageDialog } from './MessageDialogs.svelte';
	import { pickEmoji } from './EmojiPicker.svelte';
	import { reactions } from '#lib/client/reactions.svelte.ts';

	let {
		view,
		roomId,
		threadRoot,
		intro,
		focus,
		onpresent
	}: { view: TimelineView; roomId: string; threadRoot?: string; intro?: Snippet; focus?: { id: string; n: number }; onpresent?: () => void } = $props();

	/** A window of history around a message, not the live end of the room. */
	const around = untrack(() => !!view.threadRoot?.startsWith('at:'));

	let scroller = $state<HTMLDivElement>();
	let content = $state<HTMLDivElement>();
	let list = $state<HTMLDivElement>();
	let atBottom = $state(true);
	let typing = $state<string[]>([]);

	type Row = { item: TItem; grouped: boolean; tail?: boolean; gap?: boolean; at?: number } | { run: TEvent[]; id: string };

	// Three or more room events in a row (joins, name changes, settings) fold into one line.
	let expanded = $state<Record<string, boolean>>({});
	const rows = $derived.by(() => {
		// The SDK's own divider is dropped; ours goes after your fully-read event, if anyone else
		// has written since.
		const items = visible(view.items.filter((i) => i.kind !== 'readMarker'));
		const readAt = view.fullyRead ? items.findIndex((i) => i.kind === 'event' && i.eventId === view.fullyRead) : -1;
		const newSince = readAt >= 0 && items.slice(readAt + 1).some((i) => i.kind === 'event' && !i.isOwn && isMessage(i));
		const out: Row[] = [];
		for (let i = 0; i < items.length; i++) {
			if (newSince && i === readAt + 1) out.push({ item: { kind: 'readMarker', id: 'read-marker' }, grouped: false });
			const item = items[i];
			if (item.kind === 'event' && item.content.type === 'notice') {
				let j = i;
				while (j + 1 < items.length && items[j + 1].kind === 'event' && (items[j + 1] as TEvent).content.type === 'notice') j++;
				if (j - i >= 2) {
					const run = items.slice(i, j + 1) as TEvent[];
					out.push({ run, id: `run:${run[0].id}` });
					i = j;
					continue;
				}
			}
			let grouped = false;
			if (item.kind === 'event') {
				const prev = items[i - 1];
				grouped =
					!(newSince && i === readAt + 1) &&
					prev?.kind === 'event' &&
					prev.senderId === item.senderId &&
					item.ts - prev.ts < 7 * 60_000 &&
					!item.replyTo &&
					isMessage(prev) &&
					isMessage(item);
			}
			out.push({ item, grouped });
		}
		// Bubbles carry no times: a quiet time goes above a message after a pause. After a day
		// divider, the divider says it: the day and the first message's time on one line.
		let lastTs = 0;
		let dayRow: (typeof out)[number] | undefined;
		for (const r of out) {
			if (!('item' in r)) continue;
			if (r.item.kind === 'day') dayRow = r;
			if (r.item.kind !== 'event') continue;
			if (dayRow && 'item' in dayRow) dayRow.at = r.item.ts;
			r.gap = !dayRow && r.item.ts - lastTs >= 15 * 60_000;
			dayRow = undefined;
			lastTs = r.item.ts;
		}
		// The last message of a run from one sender: where bubbles put the avatar.
		for (let i = 0; i < out.length; i++) {
			const r = out[i];
			if ('item' in r) {
				const next = out[i + 1];
				r.tail = !(next && 'item' in next && next.grouped);
			}
		}
		return out;
	});

	/**
	 * Without the deleted messages and chat updates, where they're hidden: except a message that
	 * starts a thread, which is the way into it. A day with nothing left in it loses its divider.
	 */
	function visible(items: TItem[]): TItem[] {
		if (prefs.showDeleted && prefs.showUpdates) return items;
		const kept = items.filter(
			(i) =>
				i.kind !== 'event' ||
				!!i.thread ||
				(!!threadRoot && i.eventId === threadRoot) ||
				(i.content.type === 'redacted' ? prefs.showDeleted : i.content.type === 'notice' && i.content.update ? prefs.showUpdates : true)
		);
		return kept.filter((i, n) => i.kind !== 'day' || (kept[n + 1] !== undefined && kept[n + 1].kind !== 'day'));
	}

	const noticeText = (e: TEvent) => (e.content.type === 'notice' ? e.content.text : '');
	function summary(run: TEvent[]) {
		const shown = run.slice(0, 2).map(noticeText).join(', ');
		return `${shown} and ${run.length - 2} more`;
	}

	function isMessage(e: TEvent) {
		return e.content.type !== 'notice' && e.content.type !== 'call';
	}

	// Scroll position is kept by hand rather than left to the browser. At the bottom, it stays at
	// the bottom. Otherwise the row at the top of the view stays exactly where it is, whatever
	// changes above or below it: older pages, images loading, edits, reactions. Both are applied
	// from a ResizeObserver, which runs after layout and before paint, so nothing visibly jumps.

	/** Pinned to the newest message. */
	let stick = !around;
	/** The message at the top of the view, and its distance from the scroller's top edge. */
	let anchor: { el: Element; offset: number } | undefined;
	/** Where we last scrolled to ourselves; scroll events landing there aren't the user's. */
	let ours = -1;

	function measure() {
		if (!scroller || !list) return;
		stick = scroller.scrollHeight - scroller.scrollTop - scroller.clientHeight < 40;
		atBottom = stick;
		anchor = undefined;
		if (stick) return;
		const top = scroller.getBoundingClientRect().top;
		const els = list.children;
		let lo = 0;
		let hi = els.length - 1;
		while (lo < hi) {
			const mid = (lo + hi) >> 1;
			if (els[mid].getBoundingClientRect().bottom > top) hi = mid;
			else lo = mid + 1;
		}
		// Anchor on a message, not a day divider: the SDK moves those around while paginating.
		while (lo < els.length - 1 && !(els[lo] as HTMLElement).dataset.event) lo++;
		const el = els[lo];
		if (el) anchor = { el, offset: el.getBoundingClientRect().top - top };
	}

	/** The "New" marker is above the view: offer to jump up to it. */
	let markerAbove = $state(false);
	/** The divider has been on screen: no need to point at it any more. */
	let markerSeen = $state(false);
	/** `byUser`: the view moved because you scrolled, so a divider on screen has been seen. */
	function checkMarker(byUser = false) {
		const m = list?.querySelector('[data-marker]');
		if (!m || !scroller) return void (markerAbove = false);
		const r = m.getBoundingClientRect();
		const s = scroller.getBoundingClientRect();
		markerAbove = r.bottom < s.top;
		if (byUser && r.bottom >= s.top && r.top <= s.bottom) markerSeen = true;
	}
	function markAllRead() {
		markerSeen = true;
		void view.markAllRead();
	}
	// Leaving a room you've read to the end moves your fully-read marker there: only if it was on
	// screen, loaded, for long enough to have been read (not a view rebuilt while opening).
	const shownAt = Date.now();
	$effect(() => () => {
		if (atBottom && !around && !threadRoot && view.ready && Date.now() - shownAt > 2000 && document.visibilityState === 'visible') void view.markAllRead();
	});
	function toMarker() {
		ours = -1;
		list?.querySelector('[data-marker]')?.scrollIntoView({ block: 'center', behavior: 'smooth' });
	}

	function restore() {
		if (!scroller) return;
		checkMarker();
		if (stick) {
			scroller.scrollTop = scroller.scrollHeight;
			atBottom = true;
		} else if (anchor?.el.isConnected) {
			const drift = anchor.el.getBoundingClientRect().top - scroller.getBoundingClientRect().top - anchor.offset;
			if (Math.abs(drift) >= 1) scroller.scrollTop += drift;
		}
		ours = scroller.scrollTop;
		more();
	}

	/** Load older messages when near the top (or while the view isn't full yet). */
	function more() {
		if (!scroller || !view.ready) return;
		if (view.pagination === 'idle' && scroller.scrollTop < 1200) view.paginate();
		if (view.forward === 'idle' && scroller.scrollHeight - scroller.scrollTop - scroller.clientHeight < 1200) view.paginateForward();
	}

	// Scroll a message into the middle of the view and flash it, once it's rendered.
	let shown = -1;
	$effect(() => {
		const f = focus;
		void rows.length;
		if (!f || f.n === shown || !list) return;
		const el = list.querySelector(`[data-event-id="${CSS.escape(f.id)}"]`);
		if (!el) return;
		shown = f.n;
		stick = atBottom = false;
		ours = -1;
		el.scrollIntoView({ block: 'center' });
		measure();
		el.classList.add('flash');
		setTimeout(() => el.classList.remove('flash'), 1600);
	});

	$effect(() => {
		if (!scroller || !content) return;
		const ro = new ResizeObserver(restore);
		ro.observe(content);
		ro.observe(scroller);
		return () => ro.disconnect();
	});

	// A finished page may leave the view short of full: keep going, once it has been laid out
	// and the scroll position restored (two frames on), so pages aren't requested in a burst.
	$effect(() => {
		if (!view.ready || view.pagination !== 'idle') return;
		let f = requestAnimationFrame(() => (f = requestAnimationFrame(more)));
		return () => cancelAnimationFrame(f);
	});

	// Sending a message takes you down to it.
	let lastId: string | undefined;
	$effect.pre(() => {
		const last = view.items.at(-1);
		if (!last || last.id === lastId) return;
		if (lastId && last.kind === 'event' && last.isOwn && last.isLocal) {
			stick = atBottom = true;
			// Writing means you've caught up: clear the divider.
			if (untrack(() => rows.some((r) => 'item' in r && r.item.kind === 'readMarker'))) void view.markAllRead();
		}
		lastId = last.id;
	});

	// Measuring reads layout, and a phone sends a scroll event for every frame of a fling: once a
	// frame is enough.
	let scrollFrame = 0;
	function onscroll() {
		if (scrollFrame) return;
		scrollFrame = requestAnimationFrame(() => {
			scrollFrame = 0;
			// Our own scroll, reported after the content may already have changed again: keep the
			// current anchor rather than re-measuring against the new layout.
			const mine = !!scroller && Math.abs(scroller.scrollTop - ours) < 1;
			checkMarker(!mine);
			if (scroller) atBottom = scroller.scrollHeight - scroller.scrollTop - scroller.clientHeight < 40;
			if (mine) return;
			measure();
			more();
		});
	}
	$effect(() => () => cancelAnimationFrame(scrollFrame));

	// Read receipts: mark read while the newest message is on screen and the window is in front.
	// Coming back to the window counts as reading what arrived while it was away.
	let active = $state(typeof document !== 'undefined' && document.visibilityState === 'visible' && document.hasFocus());
	$effect(() => {
		const update = () => (active = document.visibilityState === 'visible' && document.hasFocus());
		addEventListener('focus', update);
		addEventListener('blur', update);
		document.addEventListener('visibilitychange', update);
		return () => {
			removeEventListener('focus', update);
			removeEventListener('blur', update);
			document.removeEventListener('visibilitychange', update);
		};
	});
	let markTimer: ReturnType<typeof setTimeout>;
	$effect(() => {
		void view.items.length;
		if (!atBottom || !active || !view.ready || around) return;
		const r = rooms.get(roomId);
		if (!threadRoot && r && r.unread.messages === 0 && r.unread.notifications === 0 && !r.unread.marked) return;
		clearTimeout(markTimer);
		markTimer = setTimeout(() => {
			if (document.visibilityState === 'visible' && document.hasFocus()) sdk.markRead({ roomId, threadRoot }).catch(() => {});
		}, 400);
		return () => clearTimeout(markTimer);
	});

	$effect(() => {
		if (threadRoot) return;
		return subscribe(`typing:${roomId}`, (ids) => (typing = ids));
	});

	// Touch: swipe a message left to reply to it, double-tap it to like it.
	const findEvent = (id: string) => view.items.find((i): i is TEvent => i.kind === 'event' && i.id === id);
	function reply(id: string) {
		const item = findEvent(id);
		if (!item) return;
		composerFor(roomId, threadRoot).reply(item);
		// Focus now, while the touch still counts as the user's: iOS only raises the keyboard then.
		scroller?.closest('section, aside')?.querySelector<HTMLTextAreaElement>('textarea')?.focus({ preventScroll: true });
	}
	function like(id: string, x: number, y: number) {
		const item = findEvent(id);
		if (!item) return;
		// A custom emoji's image isn't to hand here: only an emoji leaps out.
		if (!reactions.first.startsWith('mxc://')) burst(x, y, reactions.first);
		haptic();
		const key = reactions.first;
		if (!item.reactions.some((r) => r.key === key && r.mine)) sdk.react({ roomId, threadRoot, itemId: id, key }).catch((e) => toast(e.message, 'danger'));
	}

	// Dragging the conversation down puts the keyboard away, as in Messages.
	let dragStart: number | undefined;
	function ontouchstart(e: TouchEvent) {
		// The on-screen keyboard is up while a field has focus on a touch screen.
		const field = document.activeElement?.matches('textarea, input');
		dragStart = touch && field ? e.touches[0]?.clientY : undefined;
	}
	function ontouchmove(e: TouchEvent) {
		if (dragStart === undefined) return;
		if ((e.touches[0]?.clientY ?? 0) - dragStart > 24) {
			dragStart = undefined;
			(document.activeElement as HTMLElement | null)?.blur();
		}
	}

	function toBottom() {
		ours = -1;
		scroller?.scrollTo({ top: scroller.scrollHeight, behavior: 'smooth' });
	}

	// Selecting messages with the keyboard: the composer's
	// shortcut selects the newest; arrows move; keys act on the selected one.
	let selectedId = $state<string>();
	const articles = () => [...(list?.querySelectorAll<HTMLElement>('article[data-item-id]') ?? [])];
	function select(el: HTMLElement | undefined) {
		if (!el) return;
		selectedId = el.dataset.itemId;
		el.scrollIntoView({ block: 'nearest', behavior: 'smooth' });
	}
	$effect(() => {
		void rows;
		const id = selectedId;
		for (const el of list?.querySelectorAll('[data-selected]') ?? []) el.removeAttribute('data-selected');
		if (id) list?.querySelector(`article[data-item-id="${CSS.escape(id)}"]`)?.setAttribute('data-selected', '');
	});
	const composerEl = () => scroller?.closest('section, aside')?.querySelector<HTMLTextAreaElement>('textarea');
	function backToComposer() {
		selectedId = undefined;
		composerEl()?.focus();
	}
	function onselectkeydown(e: KeyboardEvent) {
		// Shortcuts with ⌘ or ⌥ belong to the window (moving between rooms and so on).
		if (!selectedId || e.metaKey || e.altKey || (e.ctrlKey && !(isMac && (e.key === 'j' || e.key === 'k')))) return;
		const els = articles();
		const at = els.findIndex((el) => el.dataset.itemId === selectedId);
		const item = findEvent(selectedId);
		const up = e.key === 'ArrowUp' || (isMac && e.ctrlKey && e.key === 'k');
		const down = e.key === 'ArrowDown' || (isMac && e.ctrlKey && e.key === 'j');
		let done = true;
		if (up) select(els[Math.max(0, at - 1)]);
		else if (down) {
			if (at === els.length - 1) backToComposer();
			else select(els[at + 1]);
		} else if (e.key === 'Escape') backToComposer();
		else if (item && shortcuts.matches('reply', e) && item.canReply) {
			composerFor(roomId, threadRoot).reply(item);
			backToComposer();
		} else if (item && shortcuts.matches('edit', e) && canEdit(item)) {
			composerFor(roomId, threadRoot).edit(item);
			backToComposer();
		} else if (item && shortcuts.matches('forwardMessage', e) && item.eventId) openMessageDialog('forward', { roomId, threadRoot, eventId: item.eventId });
		else if (item && shortcuts.matches('react', e) && els[at]) {
			const id = item.id;
			pickEmoji(els[at], (key) => sdk.react({ roomId, threadRoot, itemId: id, key }).catch((err) => toast(err.message, 'danger')), { roomId });
		} else done = false;
		if (done) {
			e.preventDefault();
			e.stopPropagation();
		}
	}
	/** From the composer (its shortcut sends `selectmessages`): select the newest message. */
	$effect(() => {
		const el = scroller;
		if (!el) return;
		const start = () => {
			el.focus({ preventScroll: true });
			select(articles().at(-1));
		};
		el.addEventListener('selectmessages', start);
		return () => el.removeEventListener('selectmessages', start);
	});

	const typingText = $derived.by(() => {
		const names = typing.map((id) => people.member(roomId, id)?.displayName ?? shortName(id));
		if (names.length === 0) return '';
		if (names.length === 1) return `${names[0]} is typing`;
		if (names.length === 2) return `${names[0]} and ${names[1]} are typing`;
		return 'Several people are typing';
	});
</script>


<div class="timeline-in relative min-h-0 flex-1">
	<!-- Scrolled under the header, a message is gone by the floating buttons' bottom: none of it shows behind them. -->
	<!-- svelte-ignore a11y_no_static_element_interactions -->
	<div
		bind:this={scroller}
		class="scroll h-full overflow-x-hidden outline-none [overflow-anchor:none] md:[mask-image:linear-gradient(to_bottom,transparent_46px,#000_calc(var(--head-h)+4px))]"
		tabindex="-1"
		data-timeline
		aria-label="Messages"
		{onscroll}
		{ontouchstart}
		{ontouchmove}
		onkeydown={onselectkeydown}
		onfocusout={(e) => !scroller?.contains(e.relatedTarget as Node) && !document.querySelector('dialog[open]') && (selectedId = undefined)}
	>
		<div bind:this={content} class="flex min-h-full flex-col justify-end" style="padding-top: var(--head-h, 0px); padding-right: var(--pane-w, 0px)">
			<div class="read-col shrink-0">
				{#if view.pagination === 'start' || (view.ready && view.items.some((i) => i.kind === 'start'))}
					{@render intro?.()}
				{:else}
					<div class="flex justify-center py-6 text-subtle">
						<span class="icon-[lucide--loader-circle] size-5 animate-spin"></span>
					</div>
				{/if}
			</div>
			<div bind:this={list} class="read-col" use:messageGestures={{ reply, like }}>
				{#each rows as row ('run' in row ? row.id : row.item.id)}
					{#if 'run' in row}
						<div data-event="1">
							<button
								class="group relative flex min-h-6 w-full items-center pointer-coarse:min-h-7 gap-2 py-0.5 pr-4 pl-[72px] max-sm:pl-[60px] text-left text-sm text-muted hover:text-fg sm:pr-14"
								aria-expanded={!!expanded[row.id]}
								onclick={() => (expanded[row.id] = !expanded[row.id])}
							>
								<span class="icon-[lucide--chevron-right] absolute left-[31px] size-4 max-sm:left-[23px] text-subtle transition-transform {expanded[row.id] ? 'rotate-90' : ''}"></span>
								<span class="min-w-0 truncate">{expanded[row.id] ? `${row.run.length} changes` : summary(row.run)}</span>
							</button>
							{#if expanded[row.id]}
								{#each row.run as e (e.id)}<Message item={e} grouped={false} {roomId} {threadRoot} />{/each}
							{/if}
						</div>
					{:else if row.item.kind === 'event'}
						{@const item = row.item}
						{@const grouped = row.grouped}
						<div data-event="1"><Message {item} {grouped} tail={row.tail ?? true} gap={row.gap} {roomId} {threadRoot} /></div>
						{#if threadRoot && item.eventId === threadRoot}
							{@const n = view.items.filter((i) => i.kind === 'event' && i.eventId !== threadRoot).length}
							<div class="mx-4 mt-3 mb-1 flex items-center gap-3 select-none" role="separator">
								<span class="text-xs font-medium text-subtle">{n === 1 ? '1 reply' : `${n} replies`}</span>
								<span class="h-px flex-1 bg-line"></span>
							</div>
						{/if}
					{:else if row.item.kind === 'day' && layout.bubbles}
						<p class="mt-6 mb-1 text-center text-[11px] text-subtle tabular-nums select-none" role="separator"><span class="font-semibold text-muted">{day(row.item.ts)}</span>{#if row.at}&ensp;{time(row.at)}{/if}</p>
					{:else if row.item.kind === 'day'}
						<div class="mx-4 mt-7 mb-2 flex items-center gap-3 select-none" role="separator">
							<span class="h-px flex-1 bg-line"></span>
							<span class="text-[12.5px] font-semibold text-muted">{day(row.item.ts)}</span>
							<span class="h-px flex-1 bg-line"></span>
						</div>
					{:else if row.item.kind === 'readMarker'}
						<div class="mx-4 my-1.5 flex items-center gap-2 select-none" role="separator" aria-label="New messages" data-marker>
							<span class="h-px flex-1 bg-accent/60"></span>
							<span class="text-[11px] font-semibold text-accent">New</span>
						</div>
					{:else}
						<div></div>
					{/if}
				{/each}
			</div>
			<!-- Room under the last message for the typing line, kept even when nobody types so nothing jumps. -->
			<div class="shrink-0" style="height: calc(var(--comp-h, 0px) + var(--typing-h))"></div>
		</div>
	</div>

	{#if markerAbove && !markerSeen}
		<!-- One line: placed from the middle, it had half the pane to fill, and wrapped in a pill one line tall. -->
		<div out:vanish class="floating animate-pop absolute left-1/2 z-10 flex h-8 -translate-x-1/2 items-center whitespace-nowrap rounded-full text-sm font-medium" style="top: calc(var(--head-h, 0px) + 12px)">
			<button class="flex h-full items-center gap-1.5 rounded-l-full pr-2.5 pl-3 text-accent hover:bg-hover" onclick={toMarker}>
				<span class="icon-[lucide--arrow-up] size-4"></span>New messages
			</button>
			<span class="h-4 w-px bg-line"></span>
			<button class="flex h-full items-center rounded-r-full pr-3 pl-2.5 text-muted hover:bg-hover hover:text-fg" onclick={markAllRead}>Mark read</button>
		</div>
	{/if}

	{#if typingText && atBottom && !around}
		<p out:vanish={{ scale: 1, duration: 120 }} class="typing-line animate-fade absolute flex items-center gap-2 text-[13px] text-muted" style="bottom: var(--comp-h, 0px); height: var(--typing-h); padding-top: {layout.bubbles ? 6 : 3}px; left: calc(max(0px, min(calc((100vw - var(--read-w, 100%)) / 2 - var(--side-w, 0px)), calc(100% - var(--pane-w, 0px) - var(--read-w, 100%)))) + var(--typing-inset, 72px))">
			<span class="typing-dots text-muted" aria-hidden="true"><span class="typing-dot"></span><span class="typing-dot"></span><span class="typing-dot"></span></span>
			{typingText}
		</p>
	{/if}

	{#if around || !atBottom}
		<!-- On the reading column, at the composer's right edge: it stays put as panes open and close. -->
		<div out:vanish={{ y: 6, scale: 1 }} class="pointer-events-none absolute inset-x-0 z-10" style="bottom: calc(var(--comp-h, 0px) + 12px); padding-right: var(--pane-w, 0px)">
		<div class="read-col flex justify-end px-3">
			{#if around}
				<button class="floating animate-pop pointer-events-auto flex h-10 items-center gap-1.5 rounded-full pr-4 pl-3.5 text-sm font-medium text-muted hover:text-fg" onclick={onpresent}>
					<span class="icon-[lucide--arrow-down] size-4"></span>Jump to present
				</button>
			{:else}
				<!-- Scrolled up while someone types: the dots come along on the way back down. -->
				<button class="floating animate-pop pointer-events-auto grid size-10 place-items-center rounded-full text-muted hover:text-fg" aria-label={typingText ? `Jump to latest · ${typingText}` : 'Jump to latest'} title={typingText || undefined} onclick={toBottom}>
					{#if typingText}
						<span class="flex items-center gap-[3px]" aria-hidden="true"><span class="typing-dot"></span><span class="typing-dot"></span><span class="typing-dot"></span></span>
					{:else}
						<span class="icon-[lucide--arrow-down] size-4"></span>
					{/if}
				</button>
			{/if}
		</div>
		</div>
	{/if}
</div>

<style>
	:global(article[data-selected]) {
		background-color: var(--color-hover);
		box-shadow: inset 0 0 0 2px color-mix(in oklab, var(--color-accent) 70%, transparent);
	}
</style>
