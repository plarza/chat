<script lang="ts">
	import { fromAction } from 'svelte/attachments';
	import { layout, prefs } from '#lib/client/prefs.svelte.ts';
	import { vanish } from '#lib/client/motion.ts';
	import type { Snippet } from 'svelte';
	import { dialogs, List, toast } from '#ui';
	import { ChatHistory, LIVE } from '#lib/client/history.svelte.ts';
	import { keyOf, timelineRows, type Row } from '#lib/client/timeline-rows.ts';
	import type { TEvent } from '#lib/protocol.ts';
	import { sdk, subscribe } from '#lib/client/bridge.ts';
	import { day, month, time } from '#lib/client/format.ts';
	import { galleries, lightbox } from './Lightbox.svelte';
	import { rooms, session, ui, shortName, type TimelineView } from '#lib/client/state.svelte.ts';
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
		focus
	}: { view: TimelineView; roomId: string; threadRoot?: string; intro?: Snippet; focus?: { id: string; n: number } } = $props();

	/** The conversation as the page has it; `list` draws what's on screen of it. */
	let pane = $state<HTMLDivElement>();
	let list = $state<ReturnType<typeof List<Row>>>();
	let atBottom = $state(true);
	let typing = $state<string[]>([]);

	let expanded = $state<Record<string, boolean>>({});
	const project = timelineRows();
	const options = $derived({ reveal: focus?.id, fullyRead: view.fullyRead, threadRoot, showDeleted: prefs.showDeleted, showUpdates: prefs.showUpdates });
	/** All of the chat before its live end. A thread is all live. */
	const history = untrack(() => new ChatHistory(roomId));
	$effect(() => () => history.destroy());
	/** The live end: it goes on from the page before it, the day and who's speaking too. */
	const rows = $derived.by(() => {
		const lead = history.lead;
		if (!lead || threadRoot || lead.kind !== 'event') return project(view.items, options);
		const [first] = view.items, goesOn = first?.kind === 'day' && new Date(first.ts).toDateString() === new Date(lead.ts).toDateString();
		return project([lead, ...(goesOn ? view.items.slice(1) : view.items)], options).filter((row) => !('item' in row) || row.item !== lead);
	});

	const noticeText = (e: TEvent) => (e.content.type === 'notice' ? e.content.text : '');
	function summary(run: TEvent[]) {
		const shown = run.slice(0, 2).map(noticeText).join(', ');
		return `${shown} and ${run.length - 2} more`;
	}

	const model = history.rows;
	const visible = () => pane?.querySelector<HTMLElement>('.aza-scroller') ?? undefined;
	/** What the header and the composer cover. */
	let inset = $state({ start: 0, end: 0 });
	$effect.pre(() => {
		const next = rows;
		untrack(() => history.show(next));
	});
	$effect.pre(() => {
		const opts = options;
		untrack(() => history.arrange(opts));
	});
	$effect(() => {
		if (!threadRoot && view.live !== undefined) void history.open(view.live);
	});
	// What heights go by: how wide the messages are, how large their words, and how they're laid out.
	$effect(() => {
		const el = pane, bubbles = layout.bubbles;
		if (!el || threadRoot) return undefined;
		const look = () => {
			const row = el.querySelector<HTMLElement>('.read-col');
			history.resize({ width: row?.clientWidth || el.clientWidth, text: parseFloat(getComputedStyle(row ?? el).fontSize) || 16, bubbles });
		};
		const ro = new ResizeObserver(look);
		ro.observe(el);
		return () => ro.disconnect();
	});
	let selectedId = $state<string>();
	$effect(() => {
		const el = pane;
		if (!el) return;
		const probe = el.querySelector<HTMLElement>('[data-inset]')!;
		const ro = new ResizeObserver(() => { inset = { start: probe.offsetTop, end: probe.offsetHeight }; });
		ro.observe(probe);
		ro.observe(el);
		return () => ro.disconnect();
	});

	/** The "New" marker is above the view: offer to jump up to it. */
	const marker = () => pane?.querySelector<HTMLElement>('[data-marker]');
	let markerAbove = $state(false);
	/** The divider has been on screen: no need to point at it any more. */
	let markerSeen = $state(false);
	function checkMarker() {
		const m = marker(), s = visible();
		const at = model.indexOf('read-marker');
		if (at < 0 || !s) return void (markerAbove = false);
		if (!m) return void (markerAbove = shown.from > at);
		const r = m.getBoundingClientRect(), box = s.getBoundingClientRect();
		markerAbove = r.bottom < box.top + inset.start;
		if (!markerAbove && r.top <= box.bottom - inset.end) markerSeen = true;
	}
	let shown = { from: 0, to: 0 };
	/** Messages that came below while you read further up, and those of them that name you. */
	let below = $state.raw<{ id: string; mention: boolean }[]>([]);
	function onvisible(range: { from: number; to: number }) {
		shown = range;
		checkMarker();
		if (below.length) {
			const left = below.filter((m) => model.indexOf(m.id) >= range.to);
			if (left.length !== below.length) below = left;
		}
	}
	function markAllRead() {
		markerSeen = true;
		void view.markAllRead();
	}
	// Leaving a room you've read to the end moves your fully-read marker there: only if it was on
	// screen, loaded, for long enough to have been read (not a view rebuilt while opening).
	const covered = $derived(!!lightbox.open || dialogs.count > 0 ||
		(layout.narrow && (ui.mobileView !== 'room' || (!threadRoot && !!ui.pane))));
	const foreground = () => document.visibilityState === 'visible' && document.hasFocus();
	let shownAt = Date.now();
	$effect(() => () => {
		if (atBottom && !threadRoot && view.ready && Date.now() - shownAt > 2000 && !covered && foreground()) void view.markAllRead();
	});
	const toMarker = () => list?.scrollTo('read-marker', { at: 'center', smooth: true });

	// Going to a message: once its row is here, and only once for each time it's asked for.
	let requested: number | undefined;
	/** Where the reader was before going to a message: the way back is to there. */
	let back = $state.raw<NonNullable<ReturnType<NonNullable<typeof list>['place']>>>();
	let flashing: string | undefined = $state();
	let flashTimer: ReturnType<typeof setTimeout>;
	$effect(() => () => clearTimeout(flashTimer));
	$effect(() => {
		const to = focus;
		if (!to || requested === to.n || !list || !view.ready) return;
		requested = to.n;
		untrack(() => void go(to.id, to.n));
	});
	const holds = (row: Row, id: string) => 'item' in row && row.item.kind === 'event' && (row.item.eventId === id || !!row.photos?.some((p) => p.eventId === id));
	/** To a message, wherever in the chat it is. Only in a new device's first minute can it still be on its way. */
	async function go(id: string, n: number) {
		let at: { page: number; key: string } | undefined;
		for (let tries = 0; tries < 64; tries++) {
			const here = rows.find((row) => holds(row, id));
			at = here ? { page: LIVE, key: keyOf(here) } : threadRoot ? undefined : await history.find(id);
			if (focus?.n !== n) return;
			if (at || (view.whole && history.ready) || threadRoot) break;
			await new Promise((r) => setTimeout(r, 256));
		}
		if (!at || !list) {
			toast('That message isn’t in this chat any more', { tone: 'danger' });
			return;
		}
		const was = list.place();
		await tick();
		list.scrollTo(at, { at: 'center' });
		if (opened && at.page !== LIVE) back ??= was;
		clearTimeout(flashTimer);
		flashing = at.key;
		flashTimer = setTimeout(() => (flashing = undefined), 1600);
	}
	// Opened where you left off, when what's new is more than a screenful.
	let opened = false;
	$effect(() => {
		if (opened || !view.ready || !list || !(threadRoot || history.ready)) return;
		opened = true;
		if (focus) return;
		if (model.indexOf('read-marker') >= 0) void tick().then(() => list?.scrollTo('read-marker', { at: 'start' }));
		// Further up than what's live: the line is in its page.
		else if (!threadRoot && view.fullyRead && !view.items.some((i) => i.kind === 'event' && i.eventId === view.fullyRead)) void history.find(view.fullyRead).then((at) => { if (at && !focus) list?.scrollTo({ page: at.page, key: 'read-marker' }, { at: 'start' }); });
	});

	$effect(() => {
		const mine = () => [...history.items(), ...view.items];
		galleries.add(mine);
		return () => { galleries.delete(mine); };
	});

	const forYou = (e: TEvent) => !e.isOwn && e.content.type === 'text' && !!session.value.userId && !!e.content.mentions?.includes(session.value.userId);
	let lastId: string | undefined;
	$effect.pre(() => {
		const last = view.items.at(-1);
		if (!last || last.id === lastId) return;
		if (lastId && last.kind === 'event' && last.isOwn && last.isLocal) {
			void tick().then(toBottom);
			if (untrack(() => rows.some((r) => 'item' in r && r.item.kind === 'readMarker'))) void view.markAllRead();
		}
		if (lastId && !untrack(() => atBottom)) {
			const from = view.items.findIndex((i) => i.id === lastId);
			if (from >= 0) below = [...untrack(() => below), ...view.items.slice(from + 1).flatMap((i) => i.kind === 'event' && !i.isOwn && i.content.type !== 'notice' ? [{ id: i.id, mention: forYou(i) }] : [])];
		}
		lastId = last.id;
	});

	// Read receipts: mark read while the newest message is on screen and the window is in front.
	// Coming back to the window counts as reading what arrived while it was away.
	let active = $state(typeof document !== 'undefined' && foreground());
	$effect(() => {
		const update = () => (active = foreground());
		addEventListener('focus', update);
		addEventListener('blur', update);
		document.addEventListener('visibilitychange', update);
		return () => {
			removeEventListener('focus', update);
			removeEventListener('blur', update);
			document.removeEventListener('visibilitychange', update);
		};
	});
	$effect(() => {
		if (active && !covered && atBottom && view.ready) shownAt = Date.now();
	});
	$effect(() => {
		void view.items.length;
		if (!atBottom || !active || covered || !view.ready) return;
		const r = rooms.get(roomId);
		if (!threadRoot && r && r.unread.messages === 0 && r.unread.notifications === 0 && !r.unread.marked) return;
		const markTimer = setTimeout(() => {
			if (foreground() && !covered) sdk.markRead({ roomId, threadRoot }).catch(() => {});
		}, 400);
		return () => clearTimeout(markTimer);
	});

	$effect(() => {
		if (threadRoot) return;
		return subscribe(`typing:${roomId}`, (ids) => (typing = ids));
	});

	// Touch: swipe a message left to reply to it, double-tap it to like it.
	const findEvent = (id: string) => view.items.find((i): i is TEvent => i.kind === 'event' && i.id === id) ?? history.event(id);
	function reply(id: string) {
		const item = findEvent(id);
		if (!item) return;
		composerFor(roomId, threadRoot).reply(item);
		// Focus now, while the touch still counts as the user's: iOS only raises the keyboard then.
		pane?.closest('section, aside')?.querySelector<HTMLTextAreaElement>('textarea')?.focus({ preventScroll: true });
	}
	function like(id: string, x: number, y: number) {
		const item = findEvent(id);
		if (!item) return;
		// A custom emoji's image isn't to hand here: only an emoji leaps out.
		if (!reactions.first.startsWith('mxc://')) burst(x, y, reactions.first);
		haptic();
		const key = reactions.first;
		if (!item.reactions.some((r) => r.key === key && r.mine)) sdk.react({ roomId, threadRoot, itemId: id, key }).catch((e) => toast(e.message, { tone: 'danger' }));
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
		below = [];
		back = undefined;
		list?.scrollTo('end', { smooth: true });
	}
	/** Back to where you were, then down to what names you first, then to the latest. */
	function down() {
		if (back) {
			const to = back;
			back = undefined;
			return list?.restore(to);
		}
		const first = below.find((m) => m.mention);
		if (!first) return toBottom();
		below = below.filter((m) => m !== first);
		list?.scrollTo(first.id, { at: 'center', smooth: true });
	}

	// Selecting messages with the keyboard: the composer's
	// shortcut selects the newest; arrows move; keys act on the selected one.
	function select(at: number, direction: 1 | -1) {
		for (let i = at; i >= 0 && i < model.total; i += direction) {
			const row = model.at(i);
			if (!row) return;
			if ('run' in row || row.item.kind !== 'event' || row.item.content.type === 'notice' || row.item.content.type === 'call') continue;
			selectedId = row.item.id;
			list?.scrollTo(keyOf(row), { smooth: true });
			return;
		}
		if (direction > 0) backToComposer();
	}
	const composerEl = () => pane?.closest('section, aside')?.querySelector<HTMLTextAreaElement>('textarea');
	function backToComposer() {
		selectedId = undefined;
		composerEl()?.focus();
	}
	function onselectkeydown(e: KeyboardEvent) {
		// Shortcuts with ⌘ or ⌥ belong to the window (moving between rooms and so on).
		if (!selectedId || e.metaKey || e.altKey || (e.ctrlKey && !(isMac && (e.key === 'j' || e.key === 'k')))) return;
		const at = model.indexOf(selectedId);
		const el = pane?.querySelector<HTMLElement>('[data-selected] article');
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
			pickEmoji(el, (key) => sdk.react({ roomId, threadRoot, itemId: id, key }).catch((err) => toast(err.message, { tone: 'danger' })), { roomId });
		} else done = false;
		if (done) {
			e.preventDefault();
			e.stopPropagation();
		}
	}
	/** From the composer (its shortcut sends `selectmessages`): select the newest message. */
	$effect(() => {
		const el = pane;
		if (!el) return;
		const start = () => {
			list?.focus();
			select(model.total - 1, -1);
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
	<!-- svelte-ignore a11y_no_static_element_interactions -->
	<div
		bind:this={pane}
		class="timeline h-full"
		tabindex="-1"
		data-timeline
		data-live={view.ready ? '' : undefined}
		data-messages={rows.length}
		{ontouchstart}
		{ontouchmove}
		onkeydown={onselectkeydown}
		onfocusout={(e) => !pane?.contains(e.relatedTarget as Node) && !document.querySelector('dialog[open]') && (selectedId = undefined)}
		{@attach fromAction(messageGestures, () => ({ reply, like }))}
	>
		<div data-inset aria-hidden="true" class="pointer-events-none absolute inset-x-0" style="top: var(--head-h, 0px); height: calc(var(--comp-h, 0px) + var(--typing-h, 0px))"></div>
		<List bind:this={list} {model} label="Messages" role="log" anchor="end" estimate={56} {inset} bind:atEnd={atBottom} bar
			mark={(i) => month(history.rows.time(i))} keep={selectedId ? ['read-marker', selectedId] : ['read-marker']} {onvisible} class="h-full">
			{#snippet before()}
				<div class="read-col">
					{#if view.ready && view.whole}{@render intro?.()}{/if}
				</div>
			{/snippet}
			{#snippet row(row: Row)}
				<div class={['read-col flow-root', { flash: flashing === keyOf(row) }]} data-row={keyOf(row)} data-selected={selectedId && 'item' in row && row.item.id === selectedId ? '' : undefined}>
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
				{const item = $derived(row.item)}
				{const grouped = $derived(row.grouped)}
				<Message {item} {grouped} photos={row.photos} tail={row.tail} gap={row.gap} {roomId} {threadRoot} />
				{#if threadRoot && item.eventId === threadRoot}
					{const n = $derived(view.items.filter((i) => i.kind === 'event' && i.eventId !== threadRoot).length)}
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
				</div>
			{/snippet}
		</List>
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

	{#if typingText && atBottom}
		<p out:vanish={{ scale: 1, duration: 120 }} class="typing-line animate-fade absolute flex items-center gap-2 text-[13px] text-muted" style="bottom: var(--comp-h, 0px); height: var(--typing-h); padding-top: {layout.bubbles ? 6 : 3}px; left: calc(max(0px, min(calc((100vw - var(--read-w, 100%)) / 2 - var(--side-w, 0px)), calc(100% - var(--pane-w, 0px) - var(--read-w, 100%)))) + var(--typing-inset, 72px))">
			<span class="typing-dots text-muted" aria-hidden="true"><span class="typing-dot"></span><span class="typing-dot"></span><span class="typing-dot"></span></span>
			{typingText}
		</p>
	{/if}

	{#if !atBottom}
		<!-- On the reading column, at the composer's right edge: it stays put as panes open and close. -->
		<div out:vanish={{ y: 6, scale: 1 }} class="pointer-events-none absolute inset-x-0 z-10" style="bottom: calc(var(--comp-h, 0px) + 12px); padding-right: var(--pane-w, 0px)">
		<div class="read-col flex justify-end px-3">
				<!-- Scrolled up while someone types: the dots come along on the way back down. -->
				<button class="floating animate-pop pointer-events-auto relative grid size-10 place-items-center rounded-full text-muted hover:text-fg" aria-label={typingText ? `Jump to latest · ${typingText}` : 'Jump to latest'} title={typingText || undefined} onclick={down}>
					{#if below.length}
						<span class="badge absolute -top-1.5 left-1/2 -translate-x-1/2">{below.some((m) => m.mention) ? `@ ${below.filter((m) => m.mention).length}` : below.length > 99 ? '99+' : below.length}</span>
					{/if}
					{#if typingText}
						<span class="flex items-center gap-[3px]" aria-hidden="true"><span class="typing-dot"></span><span class="typing-dot"></span><span class="typing-dot"></span></span>
					{:else}
						<span class="icon-[lucide--arrow-down] size-4"></span>
					{/if}
				</button>
		</div>
		</div>
	{/if}
</div>

<style>
	:global([data-selected] article) {
		background-color: var(--color-hover);
		box-shadow: inset 0 0 0 2px color-mix(in oklab, var(--color-accent) 70%, transparent);
	}
	/* Under the header a message is gone: 16px of fade, nothing half-readable behind the name. */
	.timeline :global(.aza-scroller) {
		mask-image: linear-gradient(to bottom, transparent calc(var(--head-h, 0px) - 16px), #000 var(--head-h, 0px));
		outline: none;
	}
	.timeline :global(.aza-content) {
		padding-right: var(--pane-w, 0px);
	}
</style>
