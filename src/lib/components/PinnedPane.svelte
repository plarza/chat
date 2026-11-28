<script lang="ts">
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

<aside bind:this={paneEl} use:swipeBack={{ enabled: narrow, onback: closePane }} class="pane animate-fade flex w-full max-w-[420px] shrink-0 flex-col border-l border-line bg-main max-lg:fixed max-lg:inset-y-0 max-lg:right-0 max-lg:z-30 max-lg:shadow-2xl" aria-label="Pinned messages">
	<header class="flex h-14 shrink-0 items-center gap-2 border-b border-line pr-2 pl-4">
		<button class="icon-btn -ml-3 w-8 md:hidden" aria-label="Back" onclick={() => slideAway(paneEl, closePane)}><span class="icon-[lucide--chevron-left] size-7 text-accent"></span></button>
		<h2 class="flex-1 text-base font-semibold tracking-tight">Pinned <span class="font-normal text-subtle tabular-nums">{pins.length || ''}</span></h2>
		<button class="icon-btn max-md:hidden" aria-label="Close pinned messages" onclick={() => (ui.pins = false)}><span class="icon-[lucide--x] size-[18px]"></span></button>
	</header>
	<div class="scroll flex-1 py-2">
		{#if !view?.ready}
			<div class="flex justify-center py-16 text-subtle"><span class="icon-[lucide--loader-circle] size-5 animate-spin"></span></div>
		{:else}
			{#each pins as e (e.id)}
				<!-- svelte-ignore a11y_click_events_have_key_events, a11y_no_static_element_interactions -->
				<div
					class="mx-2 mb-2 cursor-pointer rounded-xl border border-line py-1 transition-colors hover:border-line-strong [&_article]:mt-1 [&_article]:pr-3 [&_article]:hover:bg-transparent"
					onclick={(ev) => !(ev.target as HTMLElement).closest('a, button') && e.eventId && ui.jump(roomId, e.eventId)}
				>
					<Message item={e} grouped={false} {roomId} threadRoot="pinned" />
				</div>
			{:else}
				<p class="px-6 py-16 text-center text-sm text-subtle">Nothing pinned yet</p>
			{/each}
		{/if}
	</div>
</aside>
