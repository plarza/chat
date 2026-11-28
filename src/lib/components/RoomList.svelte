<script lang="ts">
	import type { RoomSummary } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { crypto, rooms, session, ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import { openMenu, type MenuItem } from './Menu.svelte';
	import NewRoom from './NewRoom.svelte';
	import { tip } from '#lib/client/tooltip.ts';
	import { short } from '#lib/client/format.ts';

	let filter = $state('');
	let collapsed = $state<Record<string, boolean>>({});
	let creating = $state<false | 'room' | 'dm'>(false);

	const title = $derived(ui.place === 'chats' ? 'Chats' : (rooms.space(ui.place)?.name ?? 'Space'));
	/** Chats lists conversations with previews; a space lists its rooms compactly. */
	const rich = $derived(ui.place === 'chats');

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
		const l = r.latest;
		if (!l) return r.topic ?? '';
		if (l.isEvent) return l.text;
		if (l.isOwn) return `You: ${l.text}`;
		return r.isDm ? l.text : `${l.senderName ?? l.senderId.replace(/^@/, '').split(':')[0]}: ${l.text}`;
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
			{ label: 'Mark as read', icon: 'icon-[lucide--check-check]', action: () => sdk.markRead({ roomId: r.id }), disabled: !unreadState(r) },
			{ label: 'Mark as unread', icon: 'icon-[lucide--circle-dot]', action: () => sdk.setMarkedUnread({ roomId: r.id, unread: true }) },
			{ label: r.isFavourite ? 'Unpin' : 'Pin', icon: r.isFavourite ? 'icon-[lucide--pin-off]' : 'icon-[lucide--pin]', separator: true, action: () => sdk.setFavourite({ roomId: r.id, favourite: !r.isFavourite }) },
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
			{ label: 'Security', icon: 'icon-[lucide--shield]', action: () => (ui.settings = 'security') },
			{ label: 'Appearance', icon: 'icon-[lucide--palette]', action: () => (ui.settings = 'appearance') },
			{ label: 'Sign out', icon: 'icon-[lucide--log-out]', danger: true, separator: true, action: () => sdk.logout() }
		]);
	}

	const me = $derived(session.value);
	const syncText = $derived(me.sync === 'offline' ? 'Offline' : me.sync === 'error' ? 'Connection problem' : undefined);
</script>

{#snippet indicator(room: RoomSummary, unread: 'mention' | 'unread' | undefined)}
	{#if room.call.active}
		<span class="icon-[lucide--audio-lines] size-3.5 shrink-0 text-success"></span>
	{/if}
	{#if room.membership === 'invited'}
		<span class="pill h-5 bg-accent-soft px-1.5 text-[11px] text-accent">Invite</span>
	{:else if unread === 'mention'}
		<span class="badge">{room.isDm ? room.unread.notifications : room.unread.mentions || '!'}</span>
	{:else if unread === 'unread'}
		<span class="size-2 shrink-0 rounded-full bg-accent"></span>
	{:else if room.notificationMode === 'mute'}
		<span class="icon-[lucide--bell-off] size-3.5 shrink-0 text-subtle"></span>
	{/if}
{/snippet}

<aside class="flex w-full shrink-0 flex-col bg-sidebar md:w-[280px]">
	<header class="flex h-12 shrink-0 items-center gap-1 border-b border-line pr-2 pl-2">
		{#if ui.place !== 'chats'}
			<button class="flex h-8 min-w-0 flex-1 items-center gap-1 rounded-md px-2 text-[15px] font-semibold tracking-tight hover:bg-hover" onclick={spaceMenu}>
				<span class="truncate">{title}</span>
				<span class="icon-[lucide--chevron-down] size-4 shrink-0 text-subtle"></span>
			</button>
		{:else}
			<h2 class="min-w-0 flex-1 truncate px-2 text-[15px] font-semibold tracking-tight">{title}</h2>
			<button class="icon-btn" use:tip={'New'} aria-label="New" onclick={composeMenu}>
				<span class="icon-[lucide--square-pen] size-4"></span>
			</button>
		{/if}
	</header>

	<div class="px-2 pt-2">
		<label class="flex h-8 items-center gap-2 rounded-lg border border-line bg-main px-2.5 text-subtle transition-colors focus-within:border-line-strong focus-within:text-fg">
			<span class="icon-[lucide--search] size-3.5 shrink-0"></span>
			<input class="min-w-0 flex-1 bg-transparent text-[13px] text-fg outline-none placeholder:text-subtle" placeholder="Search" bind:value={filter} />
		</label>
	</div>

	<div class="scroll flex-1 px-2 pt-1.5 pb-3">
		{#if !rooms.loaded && sections.length === 0}
			{#each { length: 8 } as _, i (i)}
				<div class="flex h-8 items-center gap-2 px-2">
					<span class="size-4 animate-pulse rounded bg-hover"></span>
					<span class="h-3 animate-pulse rounded bg-hover" style="width:{40 + ((i * 37) % 40)}%"></span>
				</div>
			{/each}
		{/if}

		{#each sections as section (section.id)}
			{#if section.name}
				<button class="label group mt-4 mb-1 flex w-full items-center gap-1 px-2 hover:text-muted" onclick={() => (collapsed[section.id] = !collapsed[section.id])}>
					{section.name}
					<span class="icon-[lucide--chevron-down] size-3 opacity-0 transition group-hover:opacity-100 {collapsed[section.id] ? '-rotate-90 opacity-100' : ''}"></span>
				</button>
			{/if}
			{#if !collapsed[section.id]}
				<ul class="space-y-px">
					{#each section.rooms as room (room.id)}
						{@const unread = unreadState(room)}
						{@const active = ui.roomId === room.id}
						<li style="content-visibility:auto;contain-intrinsic-size:auto {rich ? 52 : 32}px">
							<button
								class="row w-full {rich ? 'h-[52px] gap-2.5' : 'h-8'} {unread ? 'text-fg' : ''}"
								aria-current={active ? 'page' : undefined}
								onclick={() => ui.open(room.id)}
								oncontextmenu={(e) => roomMenu(e, room)}
							>
								{#if rich}
									<Avatar mxc={room.avatarUrl} name={room.name} id={room.isDm ? (room.heroes[0]?.userId ?? room.id) : room.id} size={36} shape={room.isDm ? 'circle' : 'squircle'} />
								{:else if room.avatarUrl}
									<Avatar mxc={room.avatarUrl} name={room.name} id={room.id} size={18} shape="squircle" />
								{:else}
									<span class="icon-[lucide--hash] size-4 shrink-0 {unread ? 'text-muted' : 'text-subtle'}"></span>
								{/if}
								<span class="min-w-0 flex-1 text-left">
									<span class="flex items-baseline gap-2">
										<span class="min-w-0 flex-1 truncate {unread ? 'font-semibold' : rich ? 'font-medium text-fg/90' : ''}">{room.name}</span>
										{#if rich && room.latest}<span class="shrink-0 text-[11px] text-subtle tabular-nums">{short(room.latest.ts)}</span>{/if}
									</span>
									{#if rich}
										<span class="flex items-center gap-2">
											<span class="min-w-0 flex-1 truncate text-[13px] {unread ? 'text-muted' : 'text-subtle'}">{preview(room)}</span>
											{@render indicator(room, unread)}
										</span>
									{/if}
								</span>
								{#if !rich}{@render indicator(room, unread)}{/if}
							</button>
						</li>
					{/each}
				</ul>
			{/if}
		{/each}
	</div>

	{#if crypto.value.verification === 'unverified'}
		<button class="mx-2 mb-2 flex h-9 items-center gap-2 rounded-lg bg-warning/10 px-2.5 text-left text-[13px] font-medium text-warning transition-colors hover:bg-warning/15" onclick={() => (ui.settings = 'security')}>
			<span class="icon-[lucide--shield-alert] size-4 shrink-0"></span>
			<span class="flex-1">Verify this device</span>
			<span class="icon-[lucide--chevron-right] size-4 opacity-60"></span>
		</button>
	{/if}

	<footer class="flex h-[52px] shrink-0 items-center gap-1 border-t border-line px-2">
		<button class="flex h-10 min-w-0 flex-1 items-center gap-2.5 rounded-lg px-1.5 text-left hover:bg-hover" onclick={userMenu}>
			<span class="relative shrink-0">
				<Avatar mxc={me.avatarUrl} name={me.displayName ?? me.userId ?? '?'} id={me.userId} size={30} />
				<span class="absolute -right-0.5 -bottom-0.5 size-2.5 rounded-full ring-2 ring-sidebar {me.sync === 'running' ? 'bg-success' : me.sync === 'offline' || me.sync === 'error' ? 'bg-danger' : 'bg-subtle'}"></span>
			</span>
			<span class="min-w-0 flex-1 leading-tight">
				<span class="block truncate text-[13px] font-semibold">{me.displayName ?? me.userId}</span>
				<span class="block truncate text-xs text-subtle">{syncText ?? me.userId}</span>
			</span>
		</button>
		{#if me.syncing}
			<span class="icon-[lucide--loader-circle] size-3.5 shrink-0 animate-spin text-subtle"></span>
		{/if}
		<button class="icon-btn" use:tip={'Settings'} aria-label="Settings" onclick={() => (ui.settings = 'account')}>
			<span class="icon-[lucide--settings] size-4"></span>
		</button>
	</footer>
</aside>

{#if creating}
	<NewRoom kind={creating} onclose={() => (creating = false)} />
{/if}
