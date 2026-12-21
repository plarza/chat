<script lang="ts">
	import { fromAction } from 'svelte/attachments';
	import { paneOut } from '#lib/client/motion.ts';
	import Empty from './Empty.svelte';
	import { slideAway, swipeBack } from '#lib/client/gestures.ts';
	import { narrow } from '#lib/client/device.ts';
	import type { TEvent } from '#lib/protocol.ts';
	import { TimelineView, ui } from '#lib/client/state.svelte.ts';
	import Message from './Message.svelte';
	import PaneHeader from './PaneHeader.svelte';

	let { roomId }: { roomId: string } = $props();

	let view = $state<TimelineView>();
	$effect(() => {
		const v = new TimelineView(roomId, 'pinned');
		view = v;
		return () => v.destroy();
	});

	// Most recently pinned first.
	const pins = $derived((view?.items.filter((i): i is TEvent => i.kind === 'event') ?? []).toReversed());

	let paneEl = $state<HTMLElement>();
	const closePane = () => ui.closePane();
</script>

<aside bind:this={paneEl} {@attach fromAction(swipeBack, () => ({ enabled: narrow, onback: closePane }))} out:paneOut class="pane animate-fade flex w-full max-w-[420px] shrink-0 flex-col border-l border-line bg-main max-lg:fixed max-lg:inset-y-0 max-lg:right-0 max-lg:z-30 max-lg:shadow-2xl" aria-label="Pinned messages">
	<PaneHeader title="Pinned" count={pins.length} onback={() => slideAway(paneEl, closePane)} />
	<div class="scroll flex-1 pb-4">
		{#if !view?.ready}
			<div class="flex justify-center py-16 text-subtle"><span class="icon-[lucide--loader-circle] size-5 animate-spin"></span></div>
		{:else}
			{#each pins as e (e.id)}
				<!-- The whole card goes to the message; Return does too, from the keyboard. (Not a button:
				     it holds buttons of its own, its reactions.) -->
				<!-- svelte-ignore a11y_click_events_have_key_events, a11y_no_static_element_interactions, a11y_no_noninteractive_tabindex -->
				<div
					class="mx-[12px] mb-1 cursor-pointer rounded-[22px] py-1 transition-colors outline-offset-[-2px] hover:bg-hover [&_article]:mt-1 [&_article]:pr-3 [&_article]:hover:bg-transparent"
					tabindex="0"
					onclick={(ev) => !(ev.target as HTMLElement).closest('a, button') && e.eventId && ui.jump(roomId, e.eventId)}
					onkeydown={(ev) => ev.target === ev.currentTarget && (ev.key === 'Enter' || ev.key === ' ') && e.eventId && (ev.preventDefault(), ui.jump(roomId, e.eventId))}
				>
					<Message item={e} grouped={false} {roomId} threadRoot="pinned" />
				</div>
			{:else}
				<Empty icon="icon-[lucide--pin]" title="Nothing pinned yet" />
			{/each}
		{/if}
	</div>
</aside>
