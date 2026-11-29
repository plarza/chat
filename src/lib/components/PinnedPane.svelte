<script lang="ts">
	import { paneOut } from '#lib/client/motion.ts';
	import Empty from './Empty.svelte';
	import { slideAway, swipeBack } from '#lib/client/gestures.ts';
	import { narrow } from '#lib/client/native.ts';
	import type { TEvent } from '#lib/protocol.ts';
	import { TimelineView, ui } from '#lib/client/state.svelte.ts';
	import Message from './Message.svelte';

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
	const closePane = () => (ui.pins = false);
</script>

<aside bind:this={paneEl} use:swipeBack={{ enabled: narrow, onback: closePane }} out:paneOut class="pane animate-fade flex w-full max-w-[420px] shrink-0 flex-col border-l border-line bg-main max-lg:fixed max-lg:inset-y-0 max-lg:right-0 max-lg:z-30 max-lg:shadow-2xl" aria-label="Pinned messages">
	<header class="flex h-14 shrink-0 items-center gap-2 border-b border-line pr-2 pl-4 md:hidden">
		<button class="icon-btn -ml-3 w-8" aria-label="Back" onclick={() => slideAway(paneEl, closePane)}><span class="icon-[lucide--chevron-left] size-7 text-fg"></span></button>
		<h2 class="flex-1 text-base font-semibold tracking-tight">Pinned <span class="font-normal text-subtle tabular-nums">{pins.length || ''}</span></h2>
	</header>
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
				<Empty icon="icon-[lucide--pin]" title="Nothing pinned yet" hint="Pin a message from its menu to keep it here for everyone." />
			{/each}
		{/if}
	</div>
</aside>
