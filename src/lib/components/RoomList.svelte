<script lang="ts">
	import type { RoomSummary } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { crypto, rooms, session, ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import { openMenu, type MenuItem } from './Menu.svelte';
	import NewRoom from './NewRoom.svelte';

	let filter = $state('');
	let collapsed = $state<Record<string, boolean>>({});
	let creating = $state<false | 'room' | 'dm'>(false);

	const title = $derived(ui.place === 'home' ? 'Home' : ui.place === 'dms' ? 'Direct messages' : (rooms.space(ui.place)?.name ?? 'Space'));

	const sections = $derived.by(() => {
		const match = (r: RoomSummary) => !filter || r.name.toLowerCase().includes(filter.toLowerCase());
		if (ui.place === 'dms') return [{ id: 'dms', name: '', rooms: rooms.dms.filter(match) }];
		if (ui.place === 'home') {
			const favourites = rooms.home.filter((r) => r.isFavourite);
			const low = rooms.home.filter((r) => r.isLowPriority && !r.isFavourite);
			const rest = rooms.home.filter((r) => !r.isFavourite && !r.isLowPriority);
			return [
				{ id: 'invites', name: 'Invites', rooms: rooms.invites.filter(match) },
				{ id: 'favourites', name: 'Favourites', rooms: favourites.filter(match) },
				{ id: 'rooms', name: favourites.length || low.length ? 'Rooms' : '', rooms: rest.filter(match) },
				{ id: 'low', name: 'Low priority', rooms: low.filter(match) }
			].filter((s) => s.rooms.length);
		}
		return rooms.categories(ui.place).map((c) => ({ ...c, rooms: c.rooms.filter(match) })).filter((c) => c.rooms.length);
	});

	const empty = $derived(rooms.loaded && sections.every((s) => s.rooms.length === 0) && !filter);

	function unreadState(r: RoomSummary): 'mention' | 'unread' | undefined {
		if (r.membership === 'invited') return 'mention';
		if (r.notificationMode === 'mute') return undefined;
		if (r.unread.mentions > 0 || (r.isDm && r.unread.notifications > 0)) return 'mention';
		if (r.unread.marked || r.unread.notifications > 0 || (r.notificationMode !== 'mentions' && r.unread.messages > 0)) return 'unread';
	}

	function roomMenu(e: MouseEvent, r: RoomSummary) {
		const items: MenuItem[] = [
			{ label: 'Mark as read', icon: 'icon-[lucide--check-check]', action: () => sdk.markRead({ roomId: r.id }), disabled: !unreadState(r) },
			{ label: 'Mark as unread', icon: 'icon-[lucide--circle-dot]', action: () => sdk.setMarkedUnread({ roomId: r.id, unread: true }) },
			{ label: 'Favourite', icon: 'icon-[lucide--star]', checked: r.isFavourite, separator: true, action: () => sdk.setFavourite({ roomId: r.id, favourite: !r.isFavourite }) },
			{ label: 'Low priority', icon: 'icon-[lucide--arrow-down-to-line]', checked: r.isLowPriority, action: () => sdk.setLowPriority({ roomId: r.id, lowPriority: !r.isLowPriority }) },
			{ label: 'All messages', icon: 'icon-[lucide--bell-ring]', checked: r.notificationMode === 'all', separator: true, action: () => sdk.setNotificationMode({ roomId: r.id, mode: 'all' }) },
			{ label: 'Mentions only', icon: 'icon-[lucide--at-sign]', checked: r.notificationMode === 'mentions', action: () => sdk.setNotificationMode({ roomId: r.id, mode: 'mentions' }) },
			{ label: 'Mute', icon: 'icon-[lucide--bell-off]', checked: r.notificationMode === 'mute', action: () => sdk.setNotificationMode({ roomId: r.id, mode: 'mute' }) },
			{ label: 'Default notifications', icon: 'icon-[lucide--bell]', checked: !r.notificationMode, action: () => sdk.setNotificationMode({ roomId: r.id, mode: 'default' }) },
			{ label: 'Copy link', icon: 'icon-[lucide--link]', separator: true, action: async () => navigator.clipboard.writeText(await sdk.permalink({ roomId: r.id })) },
			{ label: r.isDm ? 'Close conversation' : 'Leave room', icon: 'icon-[lucide--log-out]', danger: true, action: () => sdk.leaveRoom(r.id) }
		];
		openMenu(e, items);
	}

	function spaceMenu(e: MouseEvent) {
		openMenu(e, [
			{ label: 'New room', icon: 'icon-[lucide--plus]', action: () => (creating = 'room') },
			{ label: 'Copy space link', icon: 'icon-[lucide--link]', action: async () => navigator.clipboard.writeText(await sdk.permalink({ roomId: ui.place })) },
			{ label: 'Leave space', icon: 'icon-[lucide--log-out]', danger: true, separator: true, action: () => sdk.leaveRoom(ui.place) }
		]);
	}

	function userMenu(e: MouseEvent) {
		openMenu(e, [
			{ label: 'Account', icon: 'icon-[lucide--user]', action: () => (ui.settings = 'account') },
			{ label: 'Security & encryption', icon: 'icon-[lucide--shield]', action: () => (ui.settings = 'security') },
			{ label: 'Appearance', icon: 'icon-[lucide--palette]', action: () => (ui.settings = 'appearance') },
			{ label: 'Sign out', icon: 'icon-[lucide--log-out]', danger: true, separator: true, action: () => sdk.logout() }
		]);
	}

	const me = $derived(session.value);
	const syncText = $derived(me.sync === 'offline' ? 'Offline' : me.sync === 'error' ? 'Connection problem' : undefined);
</script>

<aside class="flex w-full shrink-0 flex-col bg-sidebar md:w-[260px]">
	<header class="flex h-12 shrink-0 items-center gap-1 border-b border-line px-3 shadow-[0_1px_0_var(--color-line)]">
		{#if ui.place !== 'home' && ui.place !== 'dms'}
			<button class="row h-8 min-w-0 flex-1 font-semibold text-fg" onclick={spaceMenu}>
				<span class="truncate">{title}</span>
				<span class="icon-[lucide--chevron-down] ml-auto size-4 shrink-0 text-muted"></span>
			</button>
		{:else}
			<h2 class="min-w-0 flex-1 truncate px-1 font-semibold">{title}</h2>
			<button class="icon-btn" title={ui.place === 'dms' ? 'New message' : 'New room'} onclick={() => (creating = ui.place === 'dms' ? 'dm' : 'room')}>
				<span class="icon-[lucide--square-pen] size-[18px]"></span>
			</button>
		{/if}
	</header>

	<div class="px-2 pt-2">
		<label class="flex h-8 items-center gap-2 rounded-md bg-rail px-2.5 text-sm text-subtle focus-within:text-fg">
			<span class="icon-[lucide--search] size-4 shrink-0"></span>
			<input class="min-w-0 flex-1 bg-transparent text-fg outline-none placeholder:text-subtle" placeholder="Find a conversation" bind:value={filter} />
		</label>
	</div>

	<div class="scroll flex-1 px-2 pt-2 pb-3">
		{#if !rooms.loaded && sections.length === 0}
			{#each { length: 8 } as _, i (i)}
				<div class="mx-2 my-2.5 h-4 animate-pulse rounded bg-hover" style="width:{50 + ((i * 37) % 40)}%"></div>
			{/each}
		{:else if empty}
			<div class="px-3 py-10 text-center text-sm text-subtle">
				{ui.place === 'dms' ? 'No conversations yet.' : 'No rooms here yet.'}
			</div>
		{/if}

		{#each sections as section (section.id)}
			{#if section.name}
				<button class="label mt-3 mb-1 flex w-full items-center gap-1 px-1 hover:text-muted" onclick={() => (collapsed[section.id] = !collapsed[section.id])}>
					<span class="icon-[lucide--chevron-down] size-3 transition-transform {collapsed[section.id] ? '-rotate-90' : ''}"></span>
					{section.name}
				</button>
			{/if}
			{#if !collapsed[section.id]}
				<ul class="space-y-px">
					{#each section.rooms as room (room.id)}
						{@const unread = unreadState(room)}
						{@const active = ui.roomId === room.id}
						<li style="content-visibility:auto;contain-intrinsic-size:auto {room.isDm ? 44 : 34}px">
							<button
								class="row w-full {room.isDm ? 'h-11' : 'h-[34px]'} {unread ? 'font-semibold text-fg' : ''}"
								aria-current={active ? 'page' : undefined}
								onclick={() => ui.open(room.id)}
								oncontextmenu={(e) => roomMenu(e, room)}
							>
								{#if room.isDm}
									<Avatar mxc={room.avatarUrl} name={room.name} id={room.heroes[0]?.userId ?? room.id} size={32} />
								{:else if room.avatarUrl}
									<Avatar mxc={room.avatarUrl} name={room.name} id={room.id} size={20} shape="squircle" />
								{:else}
									<span class="icon-[lucide--hash] size-5 shrink-0 {unread ? 'text-fg' : 'text-subtle'}"></span>
								{/if}
								<span class="min-w-0 flex-1 text-left">
									<span class="block truncate">{room.name}</span>
									{#if room.isDm && room.latest}
										<span class="block truncate text-xs font-normal text-subtle">{room.latest.isOwn ? 'You: ' : ''}{room.latest.text}</span>
									{/if}
								</span>
								{#if room.call.active}
									<span class="icon-[lucide--volume-2] size-4 shrink-0 text-success" title="Call in progress"></span>
								{/if}
								{#if room.membership === 'invited'}
									<span class="rounded bg-accent px-1.5 text-[10px] font-bold text-accent-fg uppercase">Invite</span>
								{:else if unread === 'mention'}
									<span class="badge">{room.isDm ? room.unread.notifications : room.unread.mentions || '!'}</span>
								{:else if room.notificationMode === 'mute'}
									<span class="icon-[lucide--bell-off] size-3.5 shrink-0 text-subtle"></span>
								{/if}
							</button>
						</li>
					{/each}
				</ul>
			{/if}
		{/each}
	</div>

	{#if crypto.value.verification === 'unverified'}
		<button class="mx-2 mb-2 flex items-center gap-2.5 rounded-md bg-warning/10 px-3 py-2 text-left text-sm text-warning hover:bg-warning/15" onclick={() => (ui.settings = 'security')}>
			<span class="icon-[lucide--shield-alert] size-5 shrink-0"></span>
			<span><span class="block font-semibold">Verify this device</span><span class="block text-xs opacity-80">to read encrypted messages</span></span>
		</button>
	{/if}

	<footer class="flex h-14 shrink-0 items-center gap-2 bg-rail/60 px-2">
		<button class="row h-11 min-w-0 flex-1 px-1.5" onclick={userMenu}>
			<span class="relative">
				<Avatar mxc={me.avatarUrl} name={me.displayName ?? me.userId ?? '?'} id={me.userId} size={32} />
				<span class="absolute -right-0.5 -bottom-0.5 size-3 rounded-full ring-[3px] ring-rail {me.sync === 'running' ? 'bg-success' : me.sync === 'offline' || me.sync === 'error' ? 'bg-danger' : 'bg-subtle'}"></span>
			</span>
			<span class="min-w-0 flex-1 text-left leading-tight">
				<span class="block truncate text-sm font-semibold text-fg">{me.displayName ?? me.userId}</span>
				<span class="block truncate text-xs text-subtle">{syncText ?? me.userId}</span>
			</span>
		</button>
		{#if me.syncing}
			<span class="icon-[lucide--loader-circle] size-4 shrink-0 animate-spin text-subtle" title="Syncing"></span>
		{/if}
		<button class="icon-btn" title="Settings" onclick={() => (ui.settings = 'account')}>
			<span class="icon-[lucide--settings] size-[18px]"></span>
		</button>
	</footer>
</aside>

{#if creating}
	<NewRoom kind={creating} onclose={() => (creating = false)} />
{/if}
