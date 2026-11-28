<script lang="ts">
	import { rooms, ui, verification } from '#lib/client/state.svelte.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { reportFocus } from '#lib/client/notifications.ts';
	import EmojiPicker from './EmojiPicker.svelte';
	import Lightbox from './Lightbox.svelte';
	import RoomList from './RoomList.svelte';
	import RoomView from './RoomView.svelte';
	import Settings from './Settings.svelte';
	import SpaceRail from './SpaceRail.svelte';
	import Switcher from './Switcher.svelte';
	import MessageDialogs from './MessageDialogs.svelte';
	import RoomSettings, { roomSettings } from './RoomSettings.svelte';
	import Explore, { explore } from './Explore.svelte';
	import LeftRooms, { leftRooms } from './LeftRooms.svelte';
	import ProfileCard from './ProfileCard.svelte';
	import Verification from './Verification.svelte';

	let switcher = $state(false);

	function onkeydown(e: KeyboardEvent) {
		if ((e.metaKey || e.ctrlKey) && e.key.toLowerCase() === 'k') {
			e.preventDefault();
			switcher = !switcher;
		}
		// Alt+Up/Down moves between rooms in the current list; with Shift, between unread ones.
		if (e.altKey && (e.key === 'ArrowUp' || e.key === 'ArrowDown')) {
			const all = [...document.querySelectorAll<HTMLButtonElement>('aside li button.row')];
			const list = e.shiftKey ? all.filter((b) => b.dataset.unread || b.getAttribute('aria-current') === 'page') : all;
			const i = list.findIndex((b) => b.getAttribute('aria-current') === 'page');
			const next = list[i + (e.key === 'ArrowDown' ? 1 : -1)];
			if (next) {
				e.preventDefault();
				next.click();
			}
			return;
		}
		if (e.defaultPrevented || e.metaKey || e.ctrlKey || e.altKey || document.querySelector('dialog[open]')) return;
		const t = e.target as HTMLElement;
		const inField = t.isContentEditable || /^(INPUT|TEXTAREA|SELECT)$/.test(t.tagName);
		const composer = document.querySelector<HTMLTextAreaElement>('section textarea');
		// Escape marks the open room read and returns to the newest message.
		if (e.key === 'Escape' && !inField && ui.roomId) {
			sdk.markRead({ roomId: ui.roomId }).catch(() => {});
			document.querySelector('section [aria-label="Jump to latest"]')?.dispatchEvent(new MouseEvent('click'));
			return;
		}
		// Typing anywhere goes to the composer.
		if (!inField && composer && !composer.disabled && e.key.length === 1) composer.focus();
	}

	// The open room was left or forgotten: fall back to the place's list.
	$effect(() => {
		if (rooms.loaded && ui.roomId && !rooms.get(ui.roomId)) ui.open(undefined);
	});

	// On a wide screen there's room for a conversation: never leave it blank, open the first one.
	$effect(() => {
		if (!rooms.loaded || ui.roomId || matchMedia('(max-width: 767px)').matches) return;
		const first = rooms
			.categories(ui.place)
			.flatMap((c) => c.rooms)
			.find((r) => r.membership === 'joined');
		if (first) ui.open(first.id);
	});

	// The worker shows notifications in the focused tab, and not for the room it's looking at.
	$effect(() => {
		void ui.roomId;
		reportFocus();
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
				{#if !rooms.loaded}<span class="icon-[lucide--loader-circle] size-6 animate-spin text-subtle"></span>{/if}
			</div>
		{/if}
	</div>
</div>

{#if switcher}<Switcher onclose={() => (switcher = false)} />{/if}
<MessageDialogs />
{#if roomSettings.roomId}<RoomSettings />{/if}
{#if explore.open}<Explore />{/if}
{#if leftRooms.open}<LeftRooms />{/if}
<ProfileCard />
{#if ui.settings}<Settings />{/if}
{#if verification.value.step !== 'idle'}<Verification />{/if}
<EmojiPicker />
<Lightbox />
