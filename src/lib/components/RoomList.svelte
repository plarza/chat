<script lang="ts">
	import type { RoomSummary } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { crypto, prefetchRoom, rooms, session, ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import { openMenu, type MenuItem } from './Menu.svelte';
	import NewRoom from './NewRoom.svelte';
	import { openRoomSettings } from './RoomSettings.svelte';
	import { openExplore } from './Explore.svelte';
	import { leaveRoom } from '#lib/client/actions.ts';
	import { people } from '#lib/client/people.svelte.ts';
	import Thumb from './Thumb.svelte';
	import { tip } from '#lib/client/tooltip.ts';
	import { short } from '#lib/client/format.ts';
	import { composerFor } from '#lib/client/compose.svelte.ts';
	import SpaceRail from './SpaceRail.svelte';
	import { openSwitcher } from './Switcher.svelte';

	// The pointer resting on a room for a moment: it's probably next.
	let intent: ReturnType<typeof setTimeout> | undefined;
	function hoverIntent(roomId: string) {
		clearTimeout(intent);
		intent = setTimeout(() => prefetchRoom(roomId), 80);
	}

	let filter = $state('');
	let collapsed = $state<Record<string, boolean>>({});
	let creating = $state<false | 'room' | 'dm'>(false);
	let footerH = $state(76);

	const title = $derived(ui.place === 'chats' ? 'Chats' : (rooms.space(ui.place)?.name ?? 'Space'));

	const sections = $derived.by(() => {
		const q = filter.toLowerCase();
		const match = (r: RoomSummary) => !q || r.name.toLowerCase().includes(q);
		if (ui.place === 'chats') {
			// Every conversation, most recent first, pinned ones on top.
			const all = rooms.joined.filter(match);
			const pinned = all.filter((r) => r.isFavourite);
			const low = all.filter((r) => r.isLowPriority && !r.isFavourite);
			const rest = all.filter((r) => !r.isFavourite && !r.isLowPriority);
			return [
				{ id: 'invites', name: 'Invites', rooms: rooms.invites.filter(match) },
				{ id: 'pinned', name: 'Pinned', rooms: pinned },
				{ id: 'recent', name: pinned.length ? 'Recent' : '', rooms: rest },
				{ id: 'low', name: 'Low priority', rooms: low }
			].filter((s) => s.rooms.length);
		}
		return rooms.categories(ui.place).map((c) => ({ ...c, rooms: c.rooms.filter(match) })).filter((c) => c.rooms.length);
	});

	function preview(r: RoomSummary) {
		if (r.membership === 'invited') return r.isDm || !r.inviterName ? 'Invited you to chat' : `Invited by ${r.inviterName}`;
		return r.latest?.text || r.topic || 'No messages yet';
	}

	function composeMenu(e: MouseEvent) {
		openMenu(e, [
			{ label: 'New message', icon: 'icon-[lucide--message-circle]', action: () => (creating = 'dm') },
			{ label: 'New room', icon: 'icon-[lucide--hash]', action: () => (creating = 'room') }
		]);
	}

	function unreadState(r: RoomSummary): 'mention' | 'unread' | undefined {
		if (r.membership === 'invited') return 'mention';
		if (r.notificationMode === 'mute') return undefined;
		if (r.unread.mentions > 0 || (r.isDm && r.unread.notifications > 0)) return 'mention';
		if (r.unread.marked || r.unread.notifications > 0 || (r.notificationMode !== 'mentions' && r.unread.messages > 0)) return 'unread';
	}

	function roomMenu(e: MouseEvent, r: RoomSummary) {
		const items: MenuItem[] = [
			unreadState(r)
				? { label: 'Mark as read', icon: 'icon-[lucide--check-check]', action: () => sdk.markRead({ roomId: r.id, fully: true }) }
				: { label: 'Mark as unread', icon: 'icon-[lucide--circle-dot]', action: () => sdk.setMarkedUnread({ roomId: r.id, unread: true }) },
			{ label: r.isFavourite ? 'Unpin' : 'Pin', icon: r.isFavourite ? 'icon-[lucide--pin-off]' : 'icon-[lucide--pin]', separator: true, action: () => sdk.setFavourite({ roomId: r.id, favourite: !r.isFavourite }) },
			{ label: 'Low priority', icon: 'icon-[lucide--arrow-down-to-line]', checked: r.isLowPriority, action: () => sdk.setLowPriority({ roomId: r.id, lowPriority: !r.isLowPriority }) },
			{ label: 'All messages', icon: 'icon-[lucide--bell-ring]', checked: r.notificationMode === 'all', separator: true, action: () => sdk.setNotificationMode({ roomId: r.id, mode: 'all' }) },
			{ label: 'Mentions only', icon: 'icon-[lucide--at-sign]', checked: r.notificationMode === 'mentions', action: () => sdk.setNotificationMode({ roomId: r.id, mode: 'mentions' }) },
			{ label: 'Mute', icon: 'icon-[lucide--bell-off]', checked: r.notificationMode === 'mute', action: () => sdk.setNotificationMode({ roomId: r.id, mode: 'mute' }) },
			{ label: 'Default notifications', icon: 'icon-[lucide--bell]', checked: !r.notificationMode, action: () => sdk.setNotificationMode({ roomId: r.id, mode: 'default' }) },
			{ label: 'Settings', icon: 'icon-[lucide--settings]', separator: true, action: () => openRoomSettings(r.id) },
			{ label: 'Copy link', icon: 'icon-[lucide--link]', action: async () => navigator.clipboard.writeText(await sdk.permalink({ roomId: r.id })) },
			{ label: r.isDm ? 'Close conversation' : 'Leave room', icon: 'icon-[lucide--log-out]', danger: true, action: () => leaveRoom(r.id) }
		];
		openMenu(e, items);
	}

	function spaceMenu(e: MouseEvent) {
		openMenu(e, [
			{ label: 'New room', icon: 'icon-[lucide--plus]', action: () => (creating = 'room') },
			{ label: 'Add existing room', icon: 'icon-[lucide--list-plus]', action: () => openRoomSettings(ui.place, 'rooms') },
			{ label: 'Explore rooms', icon: 'icon-[lucide--compass]', action: () => openExplore(ui.place) },
			{ label: 'Space settings', icon: 'icon-[lucide--settings]', separator: true, action: () => openRoomSettings(ui.place) },
			{ label: 'Copy space link', icon: 'icon-[lucide--link]', action: async () => navigator.clipboard.writeText(await sdk.permalink({ roomId: ui.place })) },
			{ label: 'Leave space', icon: 'icon-[lucide--log-out]', danger: true, action: () => leaveRoom(ui.place) }
		]);
	}

	const me = $derived(session.value);
	const syncText = $derived(me.sync === 'offline' ? 'Offline' : me.sync === 'error' ? 'Connection problem' : undefined);
</script>

{#snippet indicator(room: RoomSummary, unread: 'mention' | 'unread' | undefined)}
	{#if room.call.active}
		<span class="icon-[lucide--audio-lines] size-4 shrink-0 text-accent"></span>
	{/if}
	{#if room.membership === 'invited'}
		<span class="pill h-[22px] bg-fg px-2.5 text-[12px] text-main">Join</span>
	{:else if unread === 'mention'}
		<span class="badge">{room.isDm ? room.unread.notifications : room.unread.mentions ? `@${room.unread.mentions}` : '!'}</span>
	{:else if unread === 'unread'}
		{#if room.unread.notifications > 0}<span class="badge bg-active text-fg">{room.unread.notifications}</span>{:else}<span class="size-2 shrink-0 rounded-full bg-fg"></span>{/if}
	{:else if room.notificationMode === 'mute'}
		<span class="icon-[lucide--bell-off] size-3.5 shrink-0 text-subtle"></span>
	{/if}
{/snippet}

<aside class="relative flex min-w-0 flex-1 flex-col bg-sidebar md:w-[344px] md:flex-none">
	<SpaceRail onspacemenu={spaceMenu} />

	<div class="flex items-center gap-2 px-[12px] pt-1 pb-2">
		<label class="flex h-[36px] min-w-0 flex-1 items-center gap-2 rounded-[11px] bg-sunken pr-2.5 pl-3 text-subtle transition-colors focus-within:text-fg" data-search>
			<span class="icon-[lucide--search] size-4 shrink-0"></span>
			<input
				class="min-w-0 flex-1 bg-transparent text-sm text-fg outline-none placeholder:text-subtle"
				placeholder={ui.place === 'chats' ? 'Search' : `Search ${title}`}
				bind:value={filter}
				onkeydown={(e) => e.key === 'Escape' && (filter = '')}
			/>
			{#if !filter}<button class="hidden rounded px-1 text-[11px] text-subtle hover:text-fg md:block" tabindex="-1" onclick={openSwitcher} use:tip={'Jump to any chat'}>⌘K</button>{/if}
		</label>
		<button class="grid size-[36px] shrink-0 place-items-center rounded-[11px] bg-sunken text-muted transition-colors hover:bg-active hover:text-fg" use:tip={ui.place === 'chats' ? 'New' : title} aria-label={ui.place === 'chats' ? 'New' : `${title} menu`} onclick={ui.place === 'chats' ? composeMenu : spaceMenu}>
			<span class="icon-[lucide--square-pen] size-[17px]"></span>
		</button>
	</div>

	<div class="scroll flex-1 px-[12px]" style="padding-bottom: calc({footerH}px + 12px)">
		{#if !rooms.loaded && sections.length === 0}
			{#each { length: 8 } as _, i (i)}
				<div class="flex h-[58px] items-center gap-3 px-[8px]">
					<span class="size-[40px] shrink-0 animate-pulse rounded-full bg-hover"></span>
					<span class="flex-1 space-y-2">
						<span class="block h-3 animate-pulse rounded bg-hover" style="width:{35 + ((i * 37) % 30)}%"></span>
						<span class="block h-2.5 animate-pulse rounded bg-hover" style="width:{50 + ((i * 23) % 40)}%"></span>
					</span>
				</div>
			{/each}
		{/if}

		{#if rooms.loaded && filter && sections.length === 0}
			<p class="px-3 py-10 text-center text-sm text-subtle">No matches</p>
		{/if}

		{#each sections as section (section.id)}
			{#if section.name}
				<button class="label group mt-3 mb-0.5 flex h-7 w-full items-center gap-1 px-[8px] hover:text-muted" onclick={() => (collapsed[section.id] = !collapsed[section.id])}>
					{section.name}
					<span class="icon-[lucide--chevron-down] size-3.5 opacity-0 transition group-hover:opacity-100 {collapsed[section.id] ? '-rotate-90 opacity-100' : ''}"></span>
				</button>
			{:else}
				<div class="h-1.5"></div>
			{/if}
			{#if !collapsed[section.id]}
				<ul class="space-y-0.5">
					{#each section.rooms as room (room.id)}
						{@const unread = unreadState(room)}
						{@const active = ui.roomId === room.id}
						{@const draft = active ? '' : composerFor(room.id).draft.trim()}
						<li style="content-visibility:auto;contain-intrinsic-size:auto 60px">
							<button
								class="row h-[58px] w-full gap-3 rounded-[11px] px-[8px] {room.notificationMode === 'mute' && !active ? 'opacity-60' : ''}"
								aria-current={active ? 'page' : undefined}
								data-unread={unread ? '' : undefined}
								onclick={() => ui.open(room.id)}
								onpointerenter={() => hoverIntent(room.id)}
								onpointerleave={() => clearTimeout(intent)}
								onpointerdown={() => prefetchRoom(room.id)}
								oncontextmenu={(e) => roomMenu(e, room)}
							>
								<Avatar
										mxc={room.avatarUrl}
										name={room.name}
										id={room.isDm ? (room.heroes[0]?.userId ?? room.id) : room.id}
										size={40}
										presence={room.isDm && room.heroes.length === 1 ? people.presence(room.heroes[0].userId) : undefined}
									/>
								<span class="min-w-0 flex-1 text-left">
									<span class="flex items-baseline gap-2">
										<span class="min-w-0 flex-1 truncate text-[15px] {unread ? 'font-semibold text-fg' : 'font-medium text-fg/90'}">{room.name}</span>
										{#if room.latest}<span class="shrink-0 text-xs tabular-nums {unread ? 'text-fg' : 'text-subtle'}">{short(room.latest.ts)}</span>{/if}
									</span>
									<span class="mt-0.5 flex items-center gap-2">
										{#if draft}
											<span class="min-w-0 flex-1 truncate text-sm text-subtle"><span class="font-medium text-accent">Draft:</span> {draft}</span>
										{:else}
											<span class="flex min-w-0 flex-1 items-center gap-1.5 text-sm {unread ? 'text-fg/80' : 'text-subtle'}">
												{#if room.latest?.thumb}<Thumb source={room.latest.thumb} size={18} />{/if}
												<span class="truncate">{preview(room)}</span>
											</span>
										{/if}
										{@render indicator(room, unread)}
									</span>
								</span>
							</button>
						</li>
					{/each}
				</ul>
			{/if}
		{/each}
	</div>

	<!-- Floats over the bottom of the list, which scrolls on beneath it. -->
	<div class="pointer-events-none absolute inset-x-0 bottom-0 flex flex-col gap-2 px-[12px] pb-[max(12px,env(safe-area-inset-bottom))] *:pointer-events-auto in-data-keyboard:pb-3" bind:clientHeight={footerH}>
		{#if crypto.value.verification === 'unverified'}
			<button class="floating flex h-11 items-center gap-2.5 rounded-[14px] px-3.5 text-left text-sm font-medium text-warning transition-colors hover:bg-hover" onclick={() => (ui.settings = 'security')}>
				<span class="icon-[lucide--shield-alert] size-[18px] shrink-0"></span>
				<span class="flex-1">Verify this device</span>
				<span class="icon-[lucide--chevron-right] size-4 opacity-60"></span>
			</button>
		{/if}
		<button class="floating group flex h-[60px] w-full items-center gap-3 rounded-[16px] px-[10px] text-left" aria-label="Settings" onclick={() => (ui.settings = 'account')} use:tip={{ text: 'Settings', side: 'top' }}>
			<span class="relative flex shrink-0">
				<Avatar mxc={me.avatarUrl} name={me.displayName ?? me.userId ?? '?'} id={me.userId} size={40} />
				<span class="absolute -right-px -bottom-px size-[12px] rounded-full ring-2 ring-float {me.sync === 'running' ? 'bg-success' : me.sync === 'offline' || me.sync === 'error' ? 'bg-danger' : 'bg-subtle'}"></span>
			</span>
			<span class="min-w-0 flex-1">
				<span class="block truncate text-[15px] font-medium">{me.displayName ?? me.userId}</span>
				<span class="block truncate text-sm text-subtle">{syncText ?? me.userId}</span>
			</span>
			{#if me.syncing}
				<span class="icon-[lucide--loader-circle] size-4 shrink-0 animate-spin text-subtle"></span>
			{:else}
				<span class="icon-[lucide--settings] size-[18px] shrink-0 text-subtle transition-colors group-hover:text-fg"></span>
			{/if}
		</button>
	</div>
</aside>

{#if creating}
	<NewRoom kind={creating} onclose={() => (creating = false)} />
{/if}
