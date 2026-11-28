<script lang="ts">
	import type { Snippet } from 'svelte';
	import type { TEvent, TItem } from '#lib/protocol.ts';
	import { sdk, subscribe } from '#lib/client/bridge.ts';
	import { day } from '#lib/client/format.ts';
	import { rooms, shortName, type TimelineView } from '#lib/client/state.svelte.ts';
	import Message from './Message.svelte';

	let { view, roomId, threadRoot, intro }: { view: TimelineView; roomId: string; threadRoot?: string; intro?: Snippet } = $props();

	let scroller = $state<HTMLDivElement>();
	let sentinel = $state<HTMLDivElement>();
	let atBottom = $state(true);
	let typing = $state<string[]>([]);

	// Newest first: the scroller is column-reverse, so the DOM starts at the bottom. That keeps the
	// view pinned to new messages and makes loading older ones never shift what's on screen.
	const rows = $derived.by(() => {
		const items = view.items;
		const out: { item: TItem; grouped: boolean }[] = [];
		for (let i = items.length - 1; i >= 0; i--) {
			const item = items[i];
			let grouped = false;
			if (item.kind === 'event') {
				const prev = items[i - 1];
				grouped =
					prev?.kind === 'event' &&
					prev.senderId === item.senderId &&
					item.ts - prev.ts < 7 * 60_000 &&
					!item.replyTo &&
					isMessage(prev) &&
					isMessage(item);
			}
			out.push({ item, grouped });
		}
		return out;
	});

	function isMessage(e: TEvent) {
		return e.content.type !== 'notice' && e.content.type !== 'call';
	}

	// Load older messages when the top comes into view, and keep loading until the view is full.
	$effect(() => {
		if (!sentinel || !scroller) return;
		const io = new IntersectionObserver(
			([e]) => {
				if (e.isIntersecting && view.ready) view.paginate();
			},
			{ root: scroller, rootMargin: '800px 0px 0px 0px' }
		);
		io.observe(sentinel);
		return () => io.disconnect();
	});
	$effect(() => {
		// Re-check after each page: if the sentinel is still visible, fetch more.
		void view.items.length;
		if (view.ready && view.pagination === 'idle' && scroller && scroller.scrollHeight <= scroller.clientHeight + 800) view.paginate();
	});

	function onscroll() {
		if (!scroller) return;
		// In a column-reverse scroller, 0 is the bottom and it goes negative upwards.
		atBottom = scroller.scrollTop > -40;
	}

	// Read receipts: mark read while the newest message is on screen and the tab is focused.
	let markTimer: ReturnType<typeof setTimeout>;
	$effect(() => {
		void view.items.length;
		if (!atBottom || !view.ready) return;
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

	function toBottom() {
		scroller?.scrollTo({ top: 0, behavior: 'smooth' });
	}

	const typingText = $derived.by(() => {
		const names = typing.map((id) => rooms.get(roomId)?.heroes.find((h) => h.userId === id)?.displayName ?? shortName(id));
		if (names.length === 0) return '';
		if (names.length === 1) return `${names[0]} is typing…`;
		if (names.length === 2) return `${names[0]} and ${names[1]} are typing…`;
		return 'Several people are typing…';
	});
</script>

<svelte:window onfocus={() => (atBottom = atBottom)} />

<div class="relative min-h-0 flex-1">
	<div bind:this={scroller} class="scroll flex h-full flex-col-reverse" {onscroll} style="overflow-anchor:none">
		<div class="h-5 shrink-0"></div>
		{#each rows as { item, grouped } (item.id)}
			{#if item.kind === 'event'}
				<!-- Skipped offscreen; visible while hovered so the toolbar can overhang. -->
				<div class="[content-visibility:auto] hover:[content-visibility:visible]" style="contain-intrinsic-size:auto {grouped ? 28 : 64}px">
					<Message {item} {grouped} {roomId} {threadRoot} />
				</div>
			{:else if item.kind === 'day'}
				<div class="mx-4 mt-6 mb-1 flex items-center gap-3" role="separator">
					<span class="h-px flex-1 bg-line"></span>
					<span class="text-[11px] font-medium text-subtle">{day(item.ts)}</span>
					<span class="h-px flex-1 bg-line"></span>
				</div>
			{:else if item.kind === 'readMarker'}
				<div class="mx-4 my-1.5 flex items-center gap-2" role="separator" aria-label="New messages">
					<span class="h-px flex-1 bg-danger/60"></span>
					<span class="text-[11px] font-medium text-danger">New</span>
				</div>
			{/if}
		{/each}

		<div bind:this={sentinel} class="shrink-0">
			{#if view.pagination === 'start' || (view.ready && view.items.some((i) => i.kind === 'start'))}
				{@render intro?.()}
			{:else}
				<div class="flex justify-center py-6 text-subtle">
					<span class="icon-[lucide--loader-circle] size-5 animate-spin"></span>
				</div>
			{/if}
		</div>
	</div>

	{#if typingText}
		<p class="animate-fade absolute bottom-0.5 left-[68px] flex items-center gap-1.5 text-xs text-muted">
			<span class="flex gap-0.5"><span class="size-1 animate-bounce rounded-full bg-muted"></span><span class="size-1 animate-bounce rounded-full bg-muted [animation-delay:120ms]"></span><span class="size-1 animate-bounce rounded-full bg-muted [animation-delay:240ms]"></span></span>
			{typingText}
		</p>
	{/if}

	{#if !atBottom}
		<button class="floating animate-pop absolute right-4 bottom-3 grid size-9 place-items-center rounded-full text-muted hover:text-fg" aria-label="Jump to latest" onclick={toBottom}>
			<span class="icon-[lucide--arrow-down] size-4"></span>
		</button>
	{/if}
</div>
