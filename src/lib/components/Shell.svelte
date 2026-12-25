<script lang="ts">
	import { fromAction } from 'svelte/attachments';
	import { rooms, ui, verification } from '#lib/client/state.svelte.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { reportFocus } from '#lib/client/notifications.ts';
	import EmojiPicker, { picker } from './EmojiPicker.svelte';
	import Lightbox, { lightbox } from './Lightbox.svelte';
	import RoomList from './RoomList.svelte';
	import RoomView from './RoomView.svelte';
	import Switcher, { switcher } from './Switcher.svelte';
	import MessageDialogs, { messageDialog } from './MessageDialogs.svelte';
	import RoomSettings from './RoomSettings.svelte';
	import Explore, { explore } from './Explore.svelte';
	import LeftRooms, { leftRooms } from './LeftRooms.svelte';
	import ProfileCard, { profileCard } from './ProfileCard.svelte';
	import Verification from './Verification.svelte';
	import { swipeBack, DURATION } from '#lib/client/gestures.ts';
	import { narrow } from '#lib/client/device.ts';
	import { onDestroy, onMount, untrack } from 'svelte';
	import { isChord, shortcuts, type ShortcutId } from '#lib/client/shortcuts.svelte.ts';
	import { layout } from '#lib/client/prefs.svelte.ts';
	import { trackPresence } from '#lib/client/presence.ts';
	import { moving } from './MoveToSpace.svelte';
	import { closeMenu } from '#ui';
	import { dismiss, toasts } from '#ui/parts/toast.svelte.ts';
	import Empty from './Empty.svelte';

	// Module state lives beyond a shell. Drop references to the old account's
	// media, room actions, and pending destructive confirmations together.
	onDestroy(() => {
		closeMenu();
		// A question still open is answered no.
		for (const d of document.querySelectorAll('dialog[open]')) d.dispatchEvent(new Event('cancel', { cancelable: true }));
		for (const t of toasts.items) dismiss(t.id);
		picker.open = lightbox.open = profileCard.open = undefined;
		messageDialog.kind = messageDialog.target = undefined;
		moving.roomId = explore.spaceId = undefined;
		switcher.open = leftRooms.open = explore.open = false;
	});

	let inbox = $state<ReturnType<typeof RoomList>>();
	function stepRoom(down: boolean, unread: boolean) {
		return inbox?.step(down, unread) ?? false;
	}

	function onkeydown(e: KeyboardEvent) {
		if (lightbox.open || !isChord(e)) return;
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
		if (!id) { present = undefined; return; }
		if (rooms.live.has(id)) present = id;
		else if (present === id && rooms.loaded) ui.open(undefined);
		else if (present !== id) present = undefined;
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

	const mentions = $derived(rooms.badge(rooms.joined).mentions);
	// The tab's title shows unread mentions; so does the icon of Chat added to a home screen or dock.
	$effect(() => {
		document.title = mentions ? `(${mentions}) Chat` : 'Chat';
		if ('setAppBadge' in navigator) void (mentions ? navigator.setAppBadge(mentions) : navigator.clearAppBadge()).catch(() => {});
	});

	// On a phone the room list and the open conversation are a stack, as in iOS: the
	// conversation slides in over the list, and a swipe right takes it away again.
	const stacked = $derived(ui.mobileView === 'room' && !!ui.roomId);
	let list = $state<HTMLDivElement>();
	/** The conversation stays on screen while it slides out. */
	let leaving = $state(false);
	let wasStacked = false;
	$effect(() => {
		const popping = wasStacked && !stacked;
		wasStacked = stacked;
		if (!popping) { leaving = false; return; }
		leaving = true;
		// The chat's settings go with it: they're its pane, not the list's.
		if (narrow()) untrack(() => ui.closePane());
		const t = setTimeout(() => (leaving = false), DURATION);
		return () => clearTimeout(t);
	});
	onMount(trackPresence);
</script>

<svelte:window {onkeydown} />

<!-- Clipped, not hidden: a hidden overflow can still be scrolled, and focus landing in the
     conversation as it slid away scrolled the whole app sideways, leaving the list a quarter off
     the screen after Back on a phone. -->
<div class="app-height relative flex overflow-clip bg-rail">
	<div
		bind:this={list}
		class="relative flex shrink-0 transition-transform duration-[420ms] ease-[cubic-bezier(0.32,0.72,0,1)] max-md:w-full {stacked ? 'max-md:-translate-x-1/4' : ''}"
		inert={layout.narrow && stacked ? true : undefined}
	>
		<RoomList bind:this={inbox} />
		<!-- Dims the list behind a conversation: an opacity the compositor animates, where a filter
		     on the list would repaint it every frame. -->
		<div data-scrim class="pointer-events-none absolute inset-0 z-30 bg-black transition-opacity duration-[420ms] ease-[cubic-bezier(0.32,0.72,0,1)] md:hidden {stacked ? 'opacity-15' : 'opacity-0'}"></div>
	</div>

	<div
		class="flex min-w-0 flex-1 max-md:absolute max-md:inset-0 max-md:z-20 max-md:shadow-[-8px_0_24px_oklch(0_0_0/0.18)] max-md:transition-[transform,visibility] max-md:duration-[420ms] max-md:ease-[cubic-bezier(0.32,0.72,0,1)] {stacked
			? ''
			: 'max-md:invisible max-md:translate-x-full max-md:shadow-none'}"
		{@attach fromAction(swipeBack, () => ({ enabled: () => narrow() && stacked && !ui.pane, onback: () => (ui.mobileView = 'list'), under: () => list }))}
	>
		{#if ui.roomId && rooms.get(ui.roomId) && (stacked || leaving || !layout.narrow)}
			{#key ui.roomId}
				<RoomView roomId={ui.roomId} />
			{/key}
		{:else}
			<div class="grid flex-1 place-items-center bg-main p-6 text-center {ui.pane?.kind === 'manage' ? 'md:pr-[368px]' : ''}">
				{#if !rooms.loaded}
					<span class="icon-[lucide--loader-circle] size-6 animate-spin text-subtle"></span>
				{:else}
					<Empty large title="Pick a chat" />
				{/if}
			</div>
		{/if}
	</div>

	<!-- The right sidebar where the open chat hasn't one of its own: a space's or another chat's
	     settings. On a phone it fills the screen. -->
	{#if ui.pane?.kind === 'manage'}
		{#key ui.pane.roomId}<RoomSettings roomId={ui.pane.roomId} />{/key}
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
