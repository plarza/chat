<script lang="ts">
	import { layout, prefs } from '#lib/client/prefs.svelte.ts';
	import { vanish } from '#lib/client/motion.ts';
	import { toast } from './Toast.svelte';
	import type { Snippet } from 'svelte';
	import { Viewport, keyOf, type Anchor } from '#lib/client/viewport.ts';
	import { timelineRows, type Row } from '#lib/client/timeline-rows.ts';
	import type { TEvent } from '#lib/protocol.ts';
	import { sdk, subscribe } from '#lib/client/bridge.ts';
	import { day, time } from '#lib/client/format.ts';
	import { rooms, shortName, type TimelineView } from '#lib/client/state.svelte.ts';
	import Message from './Message.svelte';
	import { people } from '#lib/client/people.svelte.ts';
	import { tick, untrack } from 'svelte';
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

	let expanded = $state<Record<string, boolean>>({});
	const project = timelineRows();
	const rows = $derived(project(view.items, {
		fullyRead: view.fullyRead, threadRoot, showDeleted: prefs.showDeleted, showUpdates: prefs.showUpdates
	}));

	const noticeText = (e: TEvent) => (e.content.type === 'notice' ? e.content.text : '');
	function summary(run: TEvent[]) {
		const shown = run.slice(0, 2).map(noticeText).join(', ');
		return `${shown} and ${run.length - 2} more`;
	}

	// The DOM contains the viewport, an extra screen either side and any rows
	// with an active interaction. Replaced rows lose their measurements naturally.
	const heights = new WeakMap<Row, number>();
	const nodes = new Map<Element, Row>();
	let observer: ResizeObserver | undefined;
	let revision = $state(0);
	let height = $state(900);
	let anchor = $state.raw<Anchor>();
	let pinned = $state.raw<string[]>([]);
	let selectedId = $state<string>();
	let target = $state<string>();
	let stick = !around;
	let observedTop = -1;
	const viewport = $derived(new Viewport(rows, heights));
	const visible = $derived.by(() => {
		void revision;
		return viewport.window(anchor, height, [
			'read-marker', ...pinned, ...(selectedId ? [selectedId] : []), ...(target ? [target] : [])
		]);
	});

	function track(node: HTMLElement, row: Row) {
		nodes.set(node, row);
		observer?.observe(node);
		return {
			update(next: Row) {
				const old = nodes.get(node);
				if (old && heights.has(old)) {
					const measured = heights.get(old)!;
					heights.set(next, measured);
					untrack(() => { if (viewport.resize(next, measured)) revision++; });
				}
				nodes.set(node, next);
			},
			destroy() {
				observer?.unobserve(node);
				nodes.delete(node);
			}
		};
	}

	function pinInteractions() {
		if (!list) return;
		const keep = new Set<string>();
		function pin(el: Element | null) {
			const node = el?.closest<HTMLElement>('[data-row]');
			if (node && nodes.has(node)) keep.add(node.dataset.row!);
		}
		pin(document.activeElement);
		for (const el of list.querySelectorAll('details[open], .shown, video, audio')) {
			if (!(el instanceof HTMLMediaElement) || !el.paused) pin(el);
		}
		const selection = window.getSelection();
		if (selection && !selection.isCollapsed) {
			for (const [el, row] of nodes) if (selection.containsNode(el, true)) keep.add(keyOf(row));
		}
		if (keep.size !== pinned.length || pinned.some(id => !keep.has(id))) pinned = [...keep];
	}

	function measure() {
		if (!scroller || !list) return;
		observedTop = scroller.scrollTop;
		stick = scroller.scrollHeight - scroller.scrollTop - scroller.clientHeight < 40;
		atBottom = stick;
		pinInteractions();
		if (stick) {
			anchor = undefined;
			return;
		}
		const top = scroller.getBoundingClientRect().top;
		// Include spacers in the search. A scrollbar drag can jump into a gap
		// with no mounted row. Fall back to the measured height index there.
		const children = list.children;
		let low = 0, high = children.length;
		while (low < high) {
			const middle = (low + high) >>> 1;
			if (children[middle].getBoundingClientRect().bottom <= top) low = middle + 1;
			else high = middle;
		}
		const node = children[low] as HTMLElement | undefined;
		if (node?.dataset.row) {
			const offset = node.getBoundingClientRect().top - top;
			if (offset <= 1) {
				anchor = { id: node.dataset.row, offset };
				return;
			}
		}
		anchor = viewport.anchor(top - list.getBoundingClientRect().top);
	}

	/** The "New" marker is above the view: offer to jump up to it. */
	let marker = $state<HTMLDivElement>();
	let markerAbove = $state(false);
	/** The divider has been on screen: no need to point at it any more. */
	let markerSeen = $state(false);
	/** `byUser`: the view moved because you scrolled, so a divider on screen has been seen. */
	function checkMarker(byUser = false) {
		const m = marker;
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
		observedTop = scroller?.scrollTop ?? -1;
		marker?.scrollIntoView({ block: 'center', behavior: 'smooth' });
	}

	function restore() {
		if (!scroller) return;
		// A drag or wheel can update scrollTop before the browser delivers
		// its scroll event. An earlier resize must never restore over that
		// newer position. Adopt its anchor now, even between animation frames.
		if (observedTop >= 0 && Math.abs(scroller.scrollTop - observedTop) >= 1) {
			measure();
			checkMarker(true);
			more();
			return;
		}
		checkMarker();
		if (stick) {
			scroller.scrollTop = scroller.scrollHeight;
			atBottom = true;
		} else if (anchor && list) {
			const node = list.querySelector(`[data-row="${CSS.escape(anchor.id)}"]`);
			if (node) {
				const drift = node.getBoundingClientRect().top - scroller.getBoundingClientRect().top - anchor.offset;
				if (Math.abs(drift) >= 1) scroller.scrollTop += drift;
			} else measure();
		}
		observedTop = scroller.scrollTop;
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
		if (!f || f.n === shown || !list) return;
		const row = rows.find((r) => 'run' in r ? r.run.some((e) => e.eventId === f.id) : r.item.kind === 'event' && r.item.eventId === f.id);
		if (!row) return;
		if ('run' in row) expanded[row.id] = true;
		void visible;
		const el = list.querySelector(`[data-event-id="${CSS.escape(f.id)}"]`);
		if (!el) {
			target = keyOf(row);
			return;
		}
		shown = f.n;
		stick = atBottom = false;
		el.scrollIntoView({ block: 'center' });
		const node = el.closest<HTMLElement>('[data-row]');
		if (around && node && scroller) {
			// A short context page can fit entirely on screen. Anchoring to
			// the bottom here would follow the next forward page away from
			// the hit. Keep the selected row until a real scroll takes over.
			observedTop = scroller.scrollTop;
			anchor = { id: keyOf(row), offset: node.getBoundingClientRect().top - scroller.getBoundingClientRect().top };
		} else untrack(measure);
		target = undefined;
		el.classList.add('flash');
		setTimeout(() => el.classList.remove('flash'), 1600);
	});

	$effect(() => {
		if (!scroller || !content) return;
		let resizeFrame = 0;
		let changed = false;
		const ro = new ResizeObserver((entries) => {
			for (const e of entries) {
				const row = nodes.get(e.target);
				if (!row) continue;
				const size = e.borderBoxSize[0]?.blockSize ?? e.contentRect.height;
				if (heights.get(row) !== size) {
					heights.set(row, size);
					if (viewport.resize(row, size)) changed = true;
				}
			}
			// Updating spacers in the observer resizes its own ancestors in
			// the same layout pass. Coalesce all the reads before one write.
			resizeFrame ||= requestAnimationFrame(() => {
				resizeFrame = 0;
				if (!scroller) return;
				height = scroller.clientHeight;
				if (changed) {
					changed = false;
					revision++;
				} else restore();
			});
		});
		observer = ro;
		ro.observe(content);
		ro.observe(scroller);
		for (const node of nodes.keys()) ro.observe(node);
		return () => {
			cancelAnimationFrame(resizeFrame);
			ro.disconnect();
			observer = undefined;
		};
	});

	// Correct the position against the new spacers, including prepends that
	// leave the total height unchanged. A user scroll takes precedence.
	$effect(() => {
		void visible;
		if (scroller && list && !scrollFrame) untrack(restore);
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
			anchor = undefined;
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
			const mine = !!scroller && Math.abs(scroller.scrollTop - observedTop) < 1;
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
		observedTop = scroller?.scrollTop ?? -1;
		scroller?.scrollTo({ top: scroller.scrollHeight, behavior: 'smooth' });
	}

	// Selecting messages with the keyboard: the composer's
	// shortcut selects the newest; arrows move; keys act on the selected one.
	function select(at: number, direction: 1 | -1) {
		for (let i = at; i >= 0 && i < rows.length; i += direction) {
			const row = rows[i];
			if ('run' in row || row.item.kind !== 'event' || row.item.content.type === 'notice' || row.item.content.type === 'call') continue;
			selectedId = row.item.id;
			void tick().then(() => list?.querySelector('article[data-selected]')?.scrollIntoView({ block: 'nearest', behavior: 'smooth' }));
			return;
		}
		if (direction > 0) backToComposer();
	}
	$effect(() => {
		const id = selectedId;
		if (!id) return;
		void visible;
		const el = list?.querySelector(`article[data-item-id="${CSS.escape(id)}"]`);
		el?.setAttribute('data-selected', '');
		return () => el?.removeAttribute('data-selected');
	});
	const composerEl = () => scroller?.closest('section, aside')?.querySelector<HTMLTextAreaElement>('textarea');
	function backToComposer() {
		selectedId = undefined;
		composerEl()?.focus();
	}
	function onselectkeydown(e: KeyboardEvent) {
		// Shortcuts with ⌘ or ⌥ belong to the window (moving between rooms and so on).
		if (!selectedId || e.metaKey || e.altKey || (e.ctrlKey && !(isMac && (e.key === 'j' || e.key === 'k')))) return;
		const at = viewport.index.get(selectedId) ?? -1;
		const el = list?.querySelector<HTMLElement>('article[data-selected]');
		const item = findEvent(selectedId);
		const up = e.key === 'ArrowUp' || (isMac && e.ctrlKey && e.key === 'k');
		const down = e.key === 'ArrowDown' || (isMac && e.ctrlKey && e.key === 'j');
		let done = true;
		if (up) select(at - 1, -1);
		else if (down) select(at + 1, 1);
		else if (e.key === 'Escape') backToComposer();
		else if (item && shortcuts.matches('reply', e) && item.canReply) {
			composerFor(roomId, threadRoot).reply(item);
			backToComposer();
		} else if (item && shortcuts.matches('edit', e) && canEdit(item)) {
			composerFor(roomId, threadRoot).edit(item);
			backToComposer();
		} else if (item && shortcuts.matches('forwardMessage', e) && item.eventId) openMessageDialog('forward', { roomId, threadRoot, eventId: item.eventId });
		else if (item && shortcuts.matches('react', e) && el) {
			const id = item.id;
			pickEmoji(el, (key) => sdk.react({ roomId, threadRoot, itemId: id, key }).catch((err) => toast(err.message, 'danger')), { roomId });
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
			select(rows.length - 1, -1);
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
		data-live={view.ready ? '' : undefined}
		data-messages={viewport.count}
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
						{#if !view.ready || view.pagination === 'loading'}
							<span class="icon-[lucide--loader-circle] size-5 animate-spin"></span>
						{:else}
							<span class="size-5"></span>
						{/if}
					</div>
				{/if}
			</div>
			<div bind:this={list} class="read-col" use:messageGestures={{ reply, like }}>
				{#each visible.slots as { row, gap } (keyOf(row))}
					{#if gap}<div aria-hidden="true" style:height={`${gap}px`}></div>{/if}
					<div class="flow-root" data-row={keyOf(row)} use:track={row}>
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
						<Message {item} {grouped} tail={row.tail} gap={row.gap} {roomId} {threadRoot} />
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
						<div class="mx-4 my-1.5 flex items-center gap-2 select-none" role="separator" aria-label="New messages" bind:this={marker} data-marker>
							<span class="h-px flex-1 bg-accent/60"></span>
							<span class="text-[11px] font-semibold text-accent">New</span>
						</div>
					{:else}
						<div></div>
					{/if}
					</div>
				{/each}
				{#if visible.below}<div aria-hidden="true" style:height={`${visible.below}px`}></div>{/if}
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
