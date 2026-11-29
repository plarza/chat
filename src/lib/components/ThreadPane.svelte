<script lang="ts">
	import { slideAway, swipeBack } from '#lib/client/gestures.ts';
	import { narrow } from '#lib/client/native.ts';
	import type { TEvent } from '#lib/protocol.ts';
	import { TimelineView, ui } from '#lib/client/state.svelte.ts';
	import Composer from './Composer.svelte';
	import Message from './Message.svelte';
	import Timeline from './Timeline.svelte';

	let { roomId, root, main }: { roomId: string; root: string; main: TimelineView } = $props();

	let view = $state<TimelineView>();
	$effect(() => {
		const v = new TimelineView(roomId, root);
		view = v;
		return () => v.destroy();
	});

	// The root, as the main timeline has it (the thread timeline may not include it yet).
	const rootItem = $derived(main.items.find((i): i is TEvent => i.kind === 'event' && i.eventId === root));
	const hasRootInThread = $derived(view?.items.some((i) => i.kind === 'event' && i.eventId === root) ?? false);

	function lastOwn(): TEvent | undefined {
		const items = view?.items ?? [];
		for (let i = items.length - 1; i >= 0; i--) {
			const it = items[i];
			if (it.kind === 'event' && it.isOwn && it.editable && it.content.type === 'text') return it;
		}
	}

	let paneEl = $state<HTMLElement>();
	const closePane = () => ui.openThread(undefined);
</script>

{#snippet intro()}
	{#if rootItem && !hasRootInThread}
		<div class="border-b border-line pb-3">
			<Message item={rootItem} grouped={false} {roomId} threadRoot={root} />
		</div>
	{/if}
{/snippet}

<aside bind:this={paneEl} use:swipeBack={{ enabled: narrow, onback: closePane }} class="pane animate-fade flex w-full max-w-[420px] shrink-0 flex-col border-l border-line bg-main max-lg:fixed max-lg:inset-y-0 max-lg:right-0 max-lg:z-30 max-lg:shadow-2xl" aria-label="Thread">
	<header class="flex h-14 shrink-0 items-center gap-2 border-b border-line pr-2 pl-4 md:hidden">
		<button class="icon-btn -ml-3 w-8" aria-label="Back" onclick={() => slideAway(paneEl, closePane)}><span class="icon-[lucide--chevron-left] size-7 text-fg"></span></button>
		<h2 class="flex-1 text-base font-semibold tracking-tight">Thread</h2>
	</header>
	<!-- No title on a wide screen; the close button floats in the corner the pill leaves free. -->
	<button class="absolute top-2.5 left-[12px] z-10 grid size-[41.25px] place-items-center rounded-full bg-sunken text-muted transition-colors hover:bg-active hover:text-fg max-md:hidden" aria-label="Close thread" onclick={() => ui.openThread(undefined)}><span class="icon-[lucide--x] size-[17px]"></span></button>
	{#if view}
		{#key view}
			<Timeline {view} {roomId} threadRoot={root} {intro} />
		{/key}
		<Composer {roomId} threadRoot={root} placeholder="Reply" {lastOwn} />
	{/if}
</aside>
