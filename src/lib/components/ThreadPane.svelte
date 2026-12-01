<script lang="ts">
	import { canEdit } from '#lib/client/compose.svelte.ts';
	import { paneOut } from '#lib/client/motion.ts';
	import { slideAway, swipeBack } from '#lib/client/gestures.ts';
	import { narrow } from '#lib/client/device.ts';
	import type { TEvent } from '#lib/protocol.ts';
	import { TimelineView, ui } from '#lib/client/state.svelte.ts';
	import Composer from './Composer.svelte';
	import Message from './Message.svelte';
	import Timeline from './Timeline.svelte';
	import PaneHeader from './PaneHeader.svelte';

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
			if (it.kind === 'event' && canEdit(it)) return it;
		}
	}

	let paneEl = $state<HTMLElement>();
	const closePane = () => ui.openThread(undefined);
</script>

{#snippet intro()}
	{#if rootItem && !hasRootInThread}
		<div class="pb-2">
			<Message item={rootItem} grouped={false} {roomId} threadRoot={root} />
		</div>
	{/if}
{/snippet}

<aside bind:this={paneEl} use:swipeBack={{ enabled: narrow, onback: closePane }} out:paneOut class="pane animate-fade flex w-full max-w-[420px] shrink-0 flex-col border-l border-line bg-main max-lg:fixed max-lg:inset-y-0 max-lg:right-0 max-lg:z-30 max-lg:shadow-2xl" aria-label="Thread">
	<PaneHeader title="Thread" onback={() => slideAway(paneEl, closePane)} />
	{#if view}
		{#key view}
			<Timeline {view} {roomId} threadRoot={root} {intro} />
		{/key}
		<Composer {roomId} threadRoot={root} placeholder="Reply" {lastOwn} />
	{/if}
</aside>
