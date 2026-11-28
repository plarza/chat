<script lang="ts">
	import type { TEvent } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { TimelineView, ui } from '#lib/client/state.svelte.ts';
	import Message from './Message.svelte';
	import { toast } from './Toast.svelte';

	let { roomId }: { roomId: string } = $props();

	let view = $state<TimelineView>();
	$effect(() => {
		const v = new TimelineView(roomId, 'pinned');
		view = v;
		return () => v.destroy();
	});

	// Most recently pinned first.
	const pins = $derived((view?.items.filter((i): i is TEvent => i.kind === 'event') ?? []).toReversed());

	function unpin(e: TEvent) {
		if (e.eventId) sdk.pin({ roomId, eventId: e.eventId, pinned: false }).catch((err) => toast(err.message, 'danger'));
	}
</script>

<aside class="animate-fade flex w-full max-w-[420px] shrink-0 flex-col border-l border-line bg-main max-lg:fixed max-lg:inset-y-0 max-lg:right-0 max-lg:z-30 max-lg:shadow-2xl" aria-label="Pinned messages">
	<header class="flex h-14 shrink-0 items-center gap-2 border-b border-line pr-2 pl-4">
		<h2 class="flex-1 text-base font-semibold tracking-tight">Pinned <span class="font-normal text-subtle tabular-nums">{pins.length || ''}</span></h2>
		<button class="icon-btn" aria-label="Close pinned messages" onclick={() => (ui.pins = false)}><span class="icon-[lucide--x] size-[18px]"></span></button>
	</header>
	<div class="scroll flex-1 py-2">
		{#if !view?.ready}
			<div class="flex justify-center py-16 text-subtle"><span class="icon-[lucide--loader-circle] size-5 animate-spin"></span></div>
		{:else}
			{#each pins as e (e.id)}
				<div class="group/pin relative mx-2 mb-2 rounded-xl border border-line py-1 [&_article]:mt-1 [&_article]:pr-3">
					<Message item={e} grouped={false} {roomId} threadRoot="pinned" />
					<div class="flex justify-end gap-1 px-2 pb-1">
						<button class="btn-ghost h-8 px-2.5 text-[13px]" onclick={() => unpin(e)}>Unpin</button>
						<button class="btn-soft h-8 px-2.5 text-[13px]" onclick={() => e.eventId && ui.jump(roomId, e.eventId)}>Jump</button>
					</div>
				</div>
			{:else}
				<p class="px-6 py-16 text-center text-sm text-subtle">Nothing pinned yet</p>
			{/each}
		{/if}
	</div>
</aside>
