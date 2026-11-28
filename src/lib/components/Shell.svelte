<script lang="ts">
	import { rooms, ui, verification } from '#lib/client/state.svelte.ts';
	import EmojiPicker from './EmojiPicker.svelte';
	import Lightbox from './Lightbox.svelte';
	import RoomList from './RoomList.svelte';
	import RoomView from './RoomView.svelte';
	import Settings from './Settings.svelte';
	import SpaceRail from './SpaceRail.svelte';
	import Switcher from './Switcher.svelte';
	import Verification from './Verification.svelte';

	let switcher = $state(false);

	function onkeydown(e: KeyboardEvent) {
		if ((e.metaKey || e.ctrlKey) && e.key.toLowerCase() === 'k') {
			e.preventDefault();
			switcher = !switcher;
		}
		// Alt+Up/Down moves between rooms in the current list.
		if (e.altKey && (e.key === 'ArrowUp' || e.key === 'ArrowDown')) {
			const list = [...document.querySelectorAll<HTMLButtonElement>('aside li button.row')];
			const i = list.findIndex((b) => b.getAttribute('aria-current') === 'page');
			const next = list[i + (e.key === 'ArrowDown' ? 1 : -1)];
			if (next) {
				e.preventDefault();
				next.click();
			}
		}
	}

	// The open room was left or forgotten: fall back to the place's list.
	$effect(() => {
		if (rooms.loaded && ui.roomId && !rooms.get(ui.roomId)) ui.open(undefined);
	});

	// Title shows unread mentions.
	$effect(() => {
		const { mentions } = rooms.badge(rooms.joined);
		document.title = mentions ? `(${mentions}) Chat` : 'Chat';
	});
</script>

<svelte:window {onkeydown} />

<div class="flex h-dvh overflow-hidden">
	<div class="flex shrink-0 max-md:w-full {ui.mobileView === 'room' && ui.roomId ? 'max-md:hidden' : ''}">
		<SpaceRail />
		<RoomList />
	</div>

	<div class="flex min-w-0 flex-1 {ui.mobileView === 'list' || !ui.roomId ? 'max-md:hidden' : ''}">
		{#if ui.roomId && rooms.get(ui.roomId)}
			{#key ui.roomId}
				<RoomView roomId={ui.roomId} />
			{/key}
		{:else}
			<div class="grid flex-1 place-items-center bg-main p-6 text-center">
				<div>
					<span class="icon-[lucide--messages-square] size-14 text-line-strong"></span>
					<p class="mt-3 text-muted">{rooms.loaded ? 'Pick a conversation' : 'Loading your conversations…'}</p>
					<p class="mt-1 text-sm text-subtle">Press <kbd class="rounded border border-line-strong px-1 font-sans text-xs">⌘K</kbd> to jump anywhere.</p>
				</div>
			</div>
		{/if}
	</div>
</div>

{#if switcher}<Switcher onclose={() => (switcher = false)} />{/if}
{#if ui.settings}<Settings />{/if}
{#if verification.value.step !== 'idle'}<Verification />{/if}
<EmojiPicker />
<Lightbox />
