<script lang="ts">
	import { rooms, ui, verification } from '#lib/client/state.svelte.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { reportFocus } from '#lib/client/notifications.ts';
	import EmojiPicker from './EmojiPicker.svelte';
	import Lightbox from './Lightbox.svelte';
	import RoomList from './RoomList.svelte';
	import RoomView from './RoomView.svelte';
	import SettingsPane from './SettingsPane.svelte';
	import Switcher, { switcher } from './Switcher.svelte';
	import MessageDialogs from './MessageDialogs.svelte';
	import RoomSettings, { roomSettings } from './RoomSettings.svelte';
	import Explore, { explore } from './Explore.svelte';
	import LeftRooms, { leftRooms } from './LeftRooms.svelte';
	import ProfileCard from './ProfileCard.svelte';
	import Verification from './Verification.svelte';
	import { swipeBack, DURATION } from '#lib/client/gestures.ts';
	import { narrow, native, ready } from '#lib/client/native.ts';
	import { onMount, untrack } from 'svelte';
	import { isChord, shortcuts, type ShortcutId } from '#lib/client/shortcuts.svelte.ts';
	import { layout } from '#lib/client/prefs.svelte.ts';
	import { trackPresence } from '#lib/client/presence.ts';
	import Empty from './Empty.svelte';
	import { isMac } from '#lib/client/shortcuts.svelte.ts';


	/** The next room up or down the sidebar's list; with `unread`, the next unread one. */
	function stepRoom(down: boolean, unread: boolean) {
		const all = [...document.querySelectorAll<HTMLButtonElement>('aside li button.row')];
		const list = unread ? all.filter((b) => b.dataset.unread || b.getAttribute('aria-current') === 'page') : all;
		const i = list.findIndex((b) => b.getAttribute('aria-current') === 'page');
		const next = list[i + (down ? 1 : -1)];
		next?.click();
		return !!next;
	}

	function onkeydown(e: KeyboardEvent) {
		if (!isChord(e)) return;
		const t = e.target as HTMLElement;
		const inField = t.isContentEditable || /^(INPUT|TEXTAREA|SELECT)$/.test(t.tagName);
		const dialogOpen = !!document.querySelector('dialog[open]');
		const plain = !e.metaKey && !e.ctrlKey && !e.altKey;
		// A shortcut on a plain key (Escape, a letter) leaves fields and dialogs alone.
		const can = (id: ShortcutId) => shortcuts.matches(id, e) && !(plain && (inField || dialogOpen));
		const run = (done: boolean | void) => {
			if (done === false) return;
			e.preventDefault();
			e.stopPropagation();
		};
		if (shortcuts.matches('search', e)) return run(void (switcher.open = !switcher.open));
		// Your settings, with their search ready to type in; again puts them away.
		if (shortcuts.matches('settings', e)) return run(void ui.openSettings('home', true));
		if (dialogOpen) return;
		if (can('previousChat')) return run(stepRoom(false, false));
		if (can('nextChat')) return run(stepRoom(true, false));
		if (can('previousUnread')) return run(stepRoom(false, true));
		if (can('nextUnread')) return run(stepRoom(true, true));
		if (can('back')) return run(ui.travel(-1));
		if (can('forward')) return run(ui.travel(1));
		if (e.defaultPrevented) return;
		// Marks the open room read and returns to the newest message.
		if (can('markRead') && ui.roomId) {
			sdk.markRead({ roomId: ui.roomId, fully: true }).catch(() => {});
			document.querySelector('section [aria-label="Jump to latest"]')?.dispatchEvent(new MouseEvent('click'));
			return;
		}
		// Typing anywhere goes to the composer, or with your settings open, to their search.
		const composer = ui.account
			? document.querySelector<HTMLInputElement>('aside [data-search] input')
			: document.querySelector<HTMLTextAreaElement>('section textarea');
		if (plain && !inField && composer && !composer.disabled && e.key.length === 1) composer.focus();
	}

	// The open room was left or forgotten: fall back to the place's list. Only a room the worker
	// listed and then didn't: at startup its list fills in, and the room you were in (or a link to
	// one) mustn't be dropped before it arrives.
	let present: string | undefined;
	$effect(() => {
		const id = ui.roomId;
		if (!id) return;
		if (rooms.live[id]) present = id;
		else if (present === id && rooms.loaded) ui.open(undefined);
	});

	// On a wide screen there's room for a conversation: never leave it blank, open the first one.
	$effect(() => {
		if (!rooms.loaded || ui.roomId || matchMedia('(max-width: 767px)').matches) return;
		// Chats isn't a space: its rooms are every joined one, pinned first as the list has them.
		const list = ui.place === 'chats' ? [...rooms.joined.filter((r) => r.isFavourite), ...rooms.joined.filter((r) => !r.isFavourite && !r.isLowPriority)] : rooms.categories(ui.place).flatMap((c) => c.rooms);
		const first = list.find((r) => r.membership === 'joined');
		if (first) ui.open(first.id);
	});

	// The worker shows notifications in the focused tab, and not for the room it's looking at.
	$effect(() => {
		void ui.roomId;
		reportFocus();
	});

	// Title shows unread mentions; so does the app's icon.
	$effect(() => {
		const { mentions } = rooms.badge(rooms.joined);
		document.title = mentions ? `(${mentions}) Chat` : 'Chat';
		void native?.post({ kind: 'badge', count: mentions }).catch(() => {});
	});

	// The app shows once the room list has something in it (the SDK's cache), or has loaded.
	$effect(() => {
		if (rooms.loaded || rooms.order.length) ready();
	});

	// On a phone the room list and the open conversation are a stack, as in iOS: the
	// conversation slides in over the list, and a swipe right takes it away again.
	const stacked = $derived(ui.mobileView === 'room' && !!ui.roomId);
	let list = $state<HTMLDivElement>();
	/** The conversation stays on screen while it slides out. */
	let leaving = $state(false);
	let wasStacked = false;
	$effect(() => {
		if (wasStacked && !stacked) {
			leaving = true;
			const t = setTimeout(() => (leaving = false), DURATION);
			wasStacked = stacked;
			return () => clearTimeout(t);
		}
		wasStacked = stacked;
	});
	// One thing in the sidebar at a time: opening a pane, or another chat, puts these settings away.
	let before = ui.pane;
	let beforeRoom = ui.roomId;
	$effect(() => {
		const pane = ui.pane;
		const room = ui.roomId;
		untrack(() => {
			if ((pane && pane !== before) || room !== beforeRoom) roomSettings.roomId = undefined;
			before = pane;
			beforeRoom = room;
		});
	});

	/** The open conversation is on screen, so it shows settings beside itself. */
	const inRoom = $derived(!!ui.roomId && !!rooms.get(ui.roomId) && (stacked || !layout.narrow));
	const panelOpen = () => !!(ui.threadRoot || ui.search || ui.pins || (ui.members && innerWidth < 1280));

	// iOS keeps the app in memory: back from the background, focus is reported again.
	onMount(() => native?.on('open-room', ({ roomId }: { roomId: string }) => roomId && ui.reveal(roomId)));
	onMount(trackPresence);
</script>

<svelte:window {onkeydown} />

<div class="app-height relative flex overflow-hidden bg-rail">
	<div
		bind:this={list}
		class="relative flex shrink-0 transition-transform duration-[420ms] ease-[cubic-bezier(0.32,0.72,0,1)] max-md:w-full {stacked ? 'max-md:-translate-x-1/4' : ''}"
		inert={narrow() && stacked ? true : undefined}
	>
		<RoomList />
		<!-- Dims the list behind a conversation: an opacity the compositor animates, where a filter
		     on the list would repaint it every frame. -->
		<div data-scrim class="pointer-events-none absolute inset-0 z-30 bg-black transition-opacity duration-[420ms] ease-[cubic-bezier(0.32,0.72,0,1)] md:hidden {stacked ? 'opacity-15' : 'opacity-0'}"></div>
	</div>

	<div
		class="flex min-w-0 flex-1 max-md:absolute max-md:inset-0 max-md:z-20 max-md:shadow-[-8px_0_24px_oklch(0_0_0/0.18)] max-md:transition-[transform,visibility] max-md:duration-[420ms] max-md:ease-[cubic-bezier(0.32,0.72,0,1)] {stacked
			? ''
			: 'max-md:invisible max-md:translate-x-full max-md:shadow-none'}"
		use:swipeBack={{ enabled: () => narrow() && stacked && !panelOpen(), onback: () => (ui.mobileView = 'list'), under: () => list }}
	>
		{#if ui.roomId && rooms.get(ui.roomId) && (stacked || leaving || !narrow())}
			{#key ui.roomId}
				<RoomView roomId={ui.roomId} />
			{/key}
		{:else}
			<div class="grid flex-1 place-items-center bg-main p-6 text-center {ui.settingsTab || roomSettings.roomId ? 'md:pr-[368px]' : ''}">
				{#if !rooms.loaded}
					<span class="icon-[lucide--loader-circle] size-6 animate-spin text-subtle"></span>
				{:else}
					<Empty large title="Pick a chat" hint={`Or press ${isMac ? '⌘K' : 'Ctrl K'} to find one.`} />
				{/if}
			</div>
		{/if}
	</div>

	<!-- The right sidebar where the open chat hasn't one of its own: a space's or another chat's
	     settings. On a phone it fills the screen. -->
	{#if roomSettings.roomId}
		<RoomSettings />
	{:else if ui.settingsTab && !inRoom}
		<SettingsPane />
	{/if}
</div>

{#if switcher.open}<Switcher onclose={() => (switcher.open = false)} />{/if}
<MessageDialogs />
{#if explore.open}<Explore />{/if}
{#if leftRooms.open}<LeftRooms />{/if}
<ProfileCard />
{#if verification.value.step !== 'idle'}<Verification />{/if}
<EmojiPicker />
<Lightbox />
