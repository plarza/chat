<script lang="ts">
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
</script>

{#snippet intro()}
	{#if rootItem && !hasRootInThread}
		<div class="border-b border-line pb-3">
			<Message item={rootItem} grouped={false} {roomId} threadRoot={root} />
		</div>
	{/if}
{/snippet}

<aside class="animate-fade flex w-full max-w-[420px] shrink-0 flex-col border-l border-line bg-main max-lg:fixed max-lg:inset-y-0 max-lg:right-0 max-lg:z-30 max-lg:shadow-2xl" aria-label="Thread">
	<header class="flex h-12 shrink-0 items-center gap-2 border-b border-line px-3">
		<span class="icon-[lucide--messages-square] size-5 text-subtle"></span>
		<h2 class="flex-1 font-semibold">Thread</h2>
		<button class="icon-btn" aria-label="Close thread" onclick={() => ui.openThread(undefined)}><span class="icon-[lucide--x] size-5"></span></button>
	</header>
	{#if view}
		{#key view}
			<Timeline {view} {roomId} threadRoot={root} {intro} />
		{/key}
		<Composer {roomId} threadRoot={root} placeholder="Reply in thread" {lastOwn} />
	{/if}
</aside>
