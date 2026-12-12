<script lang="ts">
	import { layout, prefs } from '#lib/client/prefs.svelte.ts';
	import Empty from './Empty.svelte';
	import type { RoomSummary } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { prepareNearby } from '#lib/client/nearby.ts';
	import { MessageSearch } from '#lib/client/search.svelte.ts';
	import SearchFooter from './SearchFooter.svelte';
	import { crypto, prefetchRoom, rooms, shortName, ui } from '#lib/client/state.svelte.ts';
	import { people } from '#lib/client/people.svelte.ts';
	import MxcImage from './MxcImage.svelte';
	import { pieces } from '#lib/client/snippet.ts';
	import Avatar from './Avatar.svelte';
	import { openMenu, type MenuItem } from './Menu.svelte';
	import NewRoom from './NewRoom.svelte';
	import Switcher from './Switcher.svelte';
	import MoveToSpace, { moving } from './MoveToSpace.svelte';
	import { toast } from './Toast.svelte';
	import { openExplore } from './Explore.svelte';
	import { leaveRoom } from '#lib/client/actions.ts';
	import Thumb from './Thumb.svelte';
	import { tip } from '#lib/client/tooltip.ts';
	import { short } from '#lib/client/format.ts';
	import { composerFor } from '#lib/client/compose.svelte.ts';
	import SpaceRail from './SpaceRail.svelte';
	import { leftRooms } from './LeftRooms.svelte';
	import AccountSettings from './AccountSettings.svelte';
	import { touch } from '#lib/client/device.ts';
	import { tick } from 'svelte';
	import { SvelteSet } from 'svelte/reactivity';

	// The button and its text stay searchable and keyboard accessible. Only
	// nearby rows need a composer subscription, presence, avatars and media.
	const nearby = new SvelteSet<string>();
	let observer: IntersectionObserver | undefined;
	let focused = $state<string>();
	function watchRoom(node: HTMLElement, key: string) {
		if (!('IntersectionObserver' in window)) {
			nearby.add(key);
			return { destroy: () => { nearby.delete(key); } };
		}
		const root = node.closest('.scroll');
		if (observer && observer.root !== root) {
			observer.disconnect();
			observer = undefined;
			nearby.clear();
		}
		observer ??= new IntersectionObserver((entries) => {
			for (const entry of entries) {
				const row = entry.target as HTMLElement;
				if (!row.isConnected) continue;
				const id = row.dataset.roomKey!;
				if (entry.isIntersecting) nearby.add(id);
				else nearby.delete(id);
			}
		}, { root, rootMargin: '900px 0px' });
		observer.observe(node);
		return { destroy() {
			observer?.unobserve(node);
			nearby.delete(key);
			if (observer?.root && !observer.root.isConnected) {
				observer.disconnect();
				observer = undefined;
			}
		} };
	}

	// The pointer resting on a room for a moment: it's probably next.
	let intent: ReturnType<typeof setTimeout> | undefined;
	function hoverIntent(roomId: string) {
		clearTimeout(intent);
		intent = setTimeout(() => prefetchRoom(roomId), 80);
	}

	let filter = $state('');
	// With your settings open, the search finds settings instead of chats.
	let settingsQuery = $state('');
	const inSettings = $derived(!!ui.account);
	$effect(() => {
		if (!rooms.loaded || inSettings || filter.trim() || !nearby.size) return;
		const ids = new Set(Array.from(nearby, (key) => JSON.parse(key)[1] as string));
		return prepareNearby(ids);
	});
	let settingsEl = $state<ReturnType<typeof AccountSettings>>();
	let searchEl = $state<HTMLInputElement>();
	// Settings opened: their search is ready to type in (not on a touch screen, where it would
	// bring up the keyboard). Closed: what was typed goes with them.
	let wasInSettings = false;
	$effect(() => {
		const now = inSettings;
		if (now && !wasInSettings && !touch) void tick().then(() => searchEl?.focus());
		if (!now) settingsQuery = '';
		wasInSettings = now;
	});
	function searchKey(e: KeyboardEvent) {
		if (inSettings && settingsEl?.key(e)) return e.preventDefault();
		// Return opens the best match, as on the iPhone, and clears the search for next time.
		if (!inSettings && e.key === 'Enter' && filter.trim() && !e.isComposing) {
			const q = filter.trim().toLowerCase();
			const found = sections.flatMap((x) => x.rooms);
			const top = found.find((r) => r.name.toLowerCase().startsWith(q)) ?? found[0];
			if (!top) return;
			e.preventDefault();
			filter = '';
			ui.open(top.id);
			if (!touch) searchEl?.blur();
			return;
		}
		if (e.key !== 'Escape') return;
		if (inSettings && !settingsQuery) {
			ui.account = undefined;
			searchEl?.blur();
		} else if (inSettings) settingsQuery = '';
		else filter = '';
	}
	let collapsed = $state<Record<string, boolean>>({});
	let creating = $state<false | 'room' | 'dm' | 'space'>(false);
	let footerH = $state(76);
	/** The space a room is being added to. */
	let adding = $state<string>();
	/** The space whose invite dialog is open. */
	let inviting = $state<string>();

	// The spaces you can put rooms in: asked again as spaces change (a new one, a new role).
	let editable = $state.raw(new Set<string>());
	$effect(() => {
		void rooms.spaces;
		sdk.editableSpaces().then((ids) => (editable = new Set(ids)), () => {});
	});

	/** The space a room sits in directly: the deepest one holding it. */
	function parentOf(roomId: string) {
		return rooms.spaces.filter((s) => s.descendants.includes(roomId)).sort((a, b) => b.level - a.level)[0]?.id;
	}

	async function addTo(spaceId: string, roomId: string) {
		const name = rooms.space(spaceId)?.name ?? 'the space';
		try {
			await sdk.addToSpace({ roomId, spaceId, move: true });
			toast(`Added ${rooms.get(roomId)?.name ?? 'room'} to ${name}`);
		} catch (e) {
			toast((e as Error).message, 'danger');
		}
	}

	async function removeFrom(spaceId: string, roomId: string) {
		try {
			await sdk.removeFromSpace({ roomId, spaceId });
			toast(`Removed from ${rooms.space(spaceId)?.name ?? 'the space'}`);
		} catch (e) {
			toast((e as Error).message, 'danger');
		}
	}

	// Then the messages that say it, in every chat (or this space's), from this device's index.
	const messages = $derived.by(() => {
		const q = filter.trim();
		if (!q || inSettings) return;
		const ids = ui.place === 'chats' ? undefined : rooms.space(ui.place)?.descendants ?? [];
		return new MessageSearch(q, ids);
	});
	$effect(() => messages?.schedule());
	const title = $derived(ui.place === 'chats' ? 'Chats' : (rooms.space(ui.place)?.name ?? 'Space'));

	const sections = $derived.by(() => {
		const q = filter.trim().toLowerCase();
		const match = (r: RoomSummary) => !q || r.name.toLowerCase().includes(q);
		if (ui.place === 'chats') {
			// Every conversation, most recent first, pinned ones on top.
			const pinned: RoomSummary[] = [], low: RoomSummary[] = [], rest: RoomSummary[] = [];
			for (const room of rooms.joined) {
				if (!match(room)) continue;
				(room.isFavourite ? pinned : room.isLowPriority ? low : rest).push(room);
			}
			const invites = rooms.invites.filter(match);
			return [
				{ id: 'invites', name: 'Invites', rooms: invites },
				{ id: 'pinned', name: 'Pinned', rooms: pinned },
				// Named when something sits above it, so it doesn't read as part of that.
				{ id: 'recent', name: pinned.length ? 'Recent' : invites.length ? 'Chats' : '', rooms: rest },
				{ id: 'low', name: 'Low priority', rooms: low }
			].filter((s) => s.rooms.length);
		}
		return rooms.categories(ui.place).map((c) => ({ ...c, rooms: c.rooms.filter(match) })).filter((c) => c.rooms.length);
	});

	/** The row's message: with chat updates hidden, the latest that isn't one. */
	function latestOf(r: RoomSummary) {
		return prefs.showUpdates || !r.latest?.update ? r.latest : r.lastMessage;
	}

	function preview(r: RoomSummary) {
		if (r.membership === 'invited') {
			// What it is first: the end of a long line is what's cut.
			if (r.isSpace) return r.inviterName ? `Space · ${r.inviterName}` : 'Space';
			return r.isDm || !r.inviterName ? 'Invited you to chat' : `Invited by ${r.inviterName}`;
		}
		// Nothing while its last message is still on its way (a slow link): "No messages yet" only once it's known.
		return latestOf(r)?.text || r.topic || (r.empty ? 'No messages yet' : '');
	}

	// The + beside the search field: everything new, in one menu. In a space, a new room goes in it.
	function addMenu(e: MouseEvent) {
		const space = ui.place === 'chats' ? undefined : ui.place;
		openMenu(e, [
			{ label: 'New message', icon: 'icon-[lucide--message-circle]', action: () => (creating = 'dm') },
			{ label: space ? `New room in ${title}` : 'New room', icon: 'icon-[lucide--hash]', action: () => (creating = 'room') },
			...(space && editable.has(space) ? [{ label: 'Add existing room', icon: 'icon-[lucide--list-plus]', action: () => (adding = space) }] : []),
			{ label: 'New space', icon: 'icon-[lucide--layers]', separator: true, action: () => (creating = 'space') },
			{ label: 'Explore rooms', icon: 'icon-[lucide--compass]', action: () => openExplore(space) },
			{ label: 'Left rooms', icon: 'icon-[lucide--archive]', action: () => (leftRooms.open = true) }
		], { alignEnd: true });
	}

	function unreadState(r: RoomSummary): 'mention' | 'unread' | undefined {
		if (r.membership === 'invited') return 'mention';
		if (r.notificationMode === 'mute') return undefined;
		if (r.unread.mentions > 0 || (r.isDm && r.unread.notifications > 0)) return 'mention';
		if (r.unread.marked || r.unread.notifications > 0 || (r.notificationMode !== 'mentions' && r.unread.messages > 0)) return 'unread';
		return undefined;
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
			{ label: 'Settings', icon: 'icon-[lucide--settings]', separator: true, action: () => ui.openRoomSettings(r.id) }
		];
		if (r.membership !== 'invited' && editable.size) {
			items.push({ label: 'Move to space', icon: 'icon-[lucide--folder-input]', action: () => (moving.roomId = r.id) });
			const parent = parentOf(r.id);
			if (parent && editable.has(parent)) items.push({ label: `Remove from ${rooms.space(parent)?.name ?? 'space'}`, icon: 'icon-[lucide--folder-minus]', action: () => removeFrom(parent, r.id) });
		}
		items.push(
			{ label: 'Copy link', icon: 'icon-[lucide--link]', action: async () => navigator.clipboard.writeText(await sdk.permalink({ roomId: r.id })) },
			{ label: r.isDm ? 'Close conversation' : 'Leave room', icon: 'icon-[lucide--log-out]', danger: true, action: () => leaveRoom(r.id) }
		);
		openMenu(e, items);
	}

	/** A space's menu: from its icon (right-click, or a long press) or the header's button. */
	function spaceMenu(e: MouseEvent, id: string = ui.place) {
		openMenu(e, [
			{ label: 'Invite people', icon: 'icon-[lucide--user-plus]', action: () => (inviting = id) },
			{ label: 'New room', icon: 'icon-[lucide--plus]', separator: true, action: () => (ui.go(id), (creating = 'room')) },
			...(editable.has(id) ? [{ label: 'Add existing room', icon: 'icon-[lucide--list-plus]', action: () => (adding = id) }] : []),
			{ label: 'Explore rooms', icon: 'icon-[lucide--compass]', action: () => openExplore(id) },
			{ label: 'Space settings', icon: 'icon-[lucide--settings]', separator: true, action: () => ui.openRoomSettings(id) },
			{ label: 'Copy space link', icon: 'icon-[lucide--link]', action: async () => navigator.clipboard.writeText(await sdk.permalink({ roomId: id })) },
			{ label: 'Leave space', icon: 'icon-[lucide--log-out]', danger: true, action: () => leaveRoom(id) }
		]);
	}

</script>

{#snippet indicator(room: RoomSummary, unread: 'mention' | 'unread' | undefined)}
	{#if room.call.active}
		<span class="icon-[lucide--audio-lines] size-4 shrink-0 text-accent"></span>
	{/if}
	{#if room.membership === 'invited'}
		<span class="pill h-7 bg-fg px-3.5 text-[13px] font-semibold text-main">Join</span>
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

	<div class="flex items-center gap-2 px-[12px] pt-[2px] pb-2">
		<label class="search min-w-0 flex-1" data-search>
			<span class="icon-[lucide--search] size-[16px] shrink-0"></span>
			<input
				bind:this={searchEl}
				placeholder={inSettings ? 'Search settings' : ui.place === 'chats' ? 'Search' : `Search ${title}`}
				aria-label={inSettings ? 'Search settings' : 'Search chats'}
				bind:value={() => (inSettings ? settingsQuery : filter), (v) => (inSettings ? (settingsQuery = v) : (filter = v))}
				onkeydown={searchKey}
				enterkeyhint={inSettings ? 'go' : 'search'}
				autocomplete="off"
				spellcheck="false"
			/>
			{#if inSettings ? settingsQuery : filter}
				<button class="clear" aria-label="Clear" onclick={() => (inSettings ? (settingsQuery = '') : (filter = ''), searchEl?.focus())}><span class="icon-[lucide--x] size-3.5"></span></button>
			{/if}
		</label>
		<!-- New things, or with your settings open, the way back to the chats. -->
		{#if inSettings}
			<button class="grid size-10 shrink-0 place-items-center rounded-full bg-sunken text-muted transition-colors hover:text-fg" use:tip={'Close settings'} aria-label="Close settings" onclick={() => (ui.account = undefined)}>
				<span class="icon-[lucide--x] size-[18px]"></span>
			</button>
		{:else}
			<button class="grid size-10 shrink-0 place-items-center rounded-full bg-sunken text-muted transition-colors hover:text-fg" use:tip={'New'} aria-label="New" onclick={addMenu}>
				<span class="icon-[lucide--plus] size-[18px]"></span>
			</button>
		{/if}
	</div>

	{#if inSettings}
		<AccountSettings bind:this={settingsEl} query={settingsQuery} onpick={() => (settingsQuery = '')} />
	{:else}
	<div class="scroll flex-1 px-[12px]" style="padding-bottom: calc({footerH}px + 12px)">
		{#if !rooms.loaded && sections.length === 0}
			{#each { length: 8 } as _, i (i)}
				<!-- The same box as a room's row: nothing moves when the rooms arrive. -->
				<div class="flex h-[60px] items-center gap-3 pr-4 pl-[9px]" aria-hidden="true">
					<span class="size-[42px] shrink-0 animate-pulse rounded-full bg-hover"></span>
					<span class="flex-1 space-y-2.5">
						<span class="block h-3 animate-pulse rounded-full bg-hover" style="width:{35 + ((i * 37) % 30)}%"></span>
						<span class="block h-2.5 animate-pulse rounded-full bg-hover" style="width:{50 + ((i * 23) % 40)}%"></span>
					</span>
				</div>
			{/each}
		{/if}

		{#if rooms.loaded && messages?.status === 'done' && sections.length === 0 && !messages.hits.length}
			<Empty icon="icon-[lucide--search-x]" title="No results" />
		{:else if rooms.loaded && sections.length === 0 && !filter}
			<!-- Nothing here yet: a new account, or an empty space. Show the way in. -->
			<Empty icon="icon-[lucide--message-circle]" title={ui.place === 'chats' ? 'No chats yet' : 'Nothing here yet'}>
				<button class="btn-primary h-9 px-4 text-[13.5px]" onclick={() => (creating = ui.place === 'chats' ? 'dm' : 'room')}>{ui.place === 'chats' ? 'New message' : 'New room'}</button>
				{#if ui.place !== 'chats' && editable.has(ui.place)}
					<button class="btn-soft h-9 px-4 text-[13.5px]" onclick={() => (adding = ui.place)}>Add existing room</button>
				{/if}
				<button class="btn-soft h-9 px-4 text-[13.5px]" onclick={() => openExplore(ui.place === 'chats' ? undefined : ui.place)}>Explore rooms</button>
			</Empty>
		{/if}

		{#each sections as section (section.id)}
			{#if section.name}
				<button class="label group mt-3.5 mb-0.5 flex h-7 w-full items-center gap-1 px-[12px] hover:text-muted" onclick={() => (collapsed[section.id] = !collapsed[section.id])}>
					{section.name}
					<span class="icon-[lucide--chevron-down] size-3.5 opacity-0 transition group-hover:opacity-100 {collapsed[section.id] ? '-rotate-90 opacity-100' : ''}"></span>
				</button>
			{:else}
				<div class="h-1.5"></div>
			{/if}
			{#if !collapsed[section.id]}
				<ul class="space-y-0.5">
					{#each section.rooms as room, i (room.id)}
						{@const key = JSON.stringify([section.id, room.id])}
						{@const unread = unreadState(room)}
						{@const latest = latestOf(room)}
						<!-- On a phone the list is all there is: nothing in it is open. -->
						{@const active = ui.roomId === room.id && !(layout.narrow && ui.mobileView === 'list')}
						<li data-room-key={key} use:watchRoom={key} style="content-visibility:auto;contain-intrinsic-size:auto 60px">
							<button
								class="row h-[60px] w-full gap-3 rounded-full pr-4 pl-[9px] {room.notificationMode === 'mute' && !active ? 'opacity-60' : ''}"
								aria-current={active ? 'page' : undefined}
								data-unread={unread ? '' : undefined}
								onfocus={() => focused = key}
								onblur={() => focused = undefined}
								onclick={() => ui.open(room.id)}
								onpointerenter={() => hoverIntent(room.id)}
								onpointerleave={() => clearTimeout(intent)}
								onpointerdown={() => prefetchRoom(room.id)}
								oncontextmenu={(e) => roomMenu(e, room)}
							>
								{#if i < 24 || active || focused === key || nearby.has(key)}
									{@const draft = active ? '' : composerFor(room.id).draft.trim()}
									<Avatar
											mxc={room.avatarUrl}
											name={room.name}
											id={room.isDm ? (room.heroes[0]?.userId ?? room.id) : room.id}
											size={42}
											shape={room.isSpace ? 'squircle' : 'circle'}
											presenceOf={room.isDm && room.heroes.length === 1 ? room.heroes[0].userId : undefined}
										/>
									<span class="min-w-0 flex-1 text-left">
										<span class="flex items-baseline gap-2">
											<span class="min-w-0 flex-1 truncate text-[15px] leading-5 tracking-[-0.01em] {unread ? 'font-bold text-fg' : 'font-medium text-fg'}">{room.name}</span>
											{#if latest}<span class="shrink-0 text-[12px] font-medium {unread ? 'text-muted' : 'text-subtle'}">{short(latest.ts)}</span>{/if}
										</span>
										<span class="mt-[3px] flex items-center gap-2">
											{#if draft}
												<span class="min-w-0 flex-1 truncate text-[13.5px] leading-[18px] text-subtle"><span class="font-medium text-accent">Draft:</span> {draft}</span>
											{:else}
												<span class="flex min-w-0 flex-1 items-center gap-1.5 text-[13.5px] leading-[18px] {unread ? 'font-medium text-fg/85' : 'text-subtle'}">
													{#if latest?.thumb}<Thumb source={latest.thumb} size={18} />{/if}
													<span class="truncate">{#if latest?.emotes && latest.text === preview(room)}{#each pieces(latest.text, '', latest.emotes, false) as p, i (i)}{#if p.mxc}<MxcImage mxc={p.mxc} size={32} class="inline-block size-[16px] object-contain align-[-3px]" alt={p.text} />{:else}{p.text}{/if}{/each}{:else}{preview(room)}{/if}</span>
												</span>
											{/if}
											{@render indicator(room, unread)}
										</span>
									</span>
								{:else}
									<span class="sr-only">{room.name} {preview(room)} {unread ? 'Unread' : ''}</span>
								{/if}
							</button>
						</li>
					{/each}
				</ul>
			{/if}
		{/each}

		{#if messages?.hits.length}
			<div class="label mt-3.5 mb-0.5 flex h-7 items-center px-[12px]">Messages</div>
			<ul class="space-y-0.5">
				{#each messages.hits as h (h.eventId)}
					{@const room = rooms.get(h.roomId)}
					<li>
						<button class="row w-full gap-3 rounded-[22px] py-2 pr-4 pl-[9px]" onclick={() => { filter = ''; ui.jump(h.roomId, h.eventId); }}>
							<Avatar mxc={h.senderAvatar ?? people.member(h.roomId, h.senderId)?.avatarUrl} name={h.senderName ?? people.member(h.roomId, h.senderId)?.displayName ?? shortName(h.senderId)} id={h.senderId} size={42} />
							<span class="min-w-0 flex-1 text-left">
								<span class="flex items-baseline gap-2">
									<span class="min-w-0 flex-1 truncate text-[15px] leading-5 font-medium tracking-[-0.01em] text-fg">{h.senderName ?? people.member(h.roomId, h.senderId)?.displayName ?? shortName(h.senderId)}{#if room && !room.isDm}<span class="text-subtle">{` in ${room.name}`}</span>{/if}</span>
									<span class="shrink-0 text-[12px] font-medium text-subtle">{short(h.ts)}</span>
								</span>
								<span class="mt-[3px] line-clamp-2 text-[13.5px] leading-[18px] break-words text-subtle">
									{#each pieces(h.text, filter.trim(), h.emotes, true) as p, i (i)}{#if p.mxc}<MxcImage mxc={p.mxc} size={32} class="inline-block size-[18px] object-contain align-[-4px]" alt={p.text} />{:else if p.hit}<span class="text-fg">{p.text}</span>{:else}{p.text}{/if}{/each}
								</span>
							</span>
						</button>
					</li>
				{/each}
			</ul>
		{/if}
		{#if messages}<SearchFooter {messages} />{/if}
	</div>

	{/if}

	<!-- Floats over the bottom of the list, which scrolls on beneath it. -->
	<div class="pointer-events-none absolute inset-x-0 bottom-0 flex flex-col gap-2 px-[12px] pb-[max(12px,env(safe-area-inset-bottom))] *:pointer-events-auto in-data-keyboard:pb-3" bind:clientHeight={footerH}>
		{#if crypto.value.verification === 'unverified' && !inSettings}
			<button class="floating flex h-11 items-center gap-2.5 rounded-full px-4 text-left text-[14px] font-medium text-warning" onclick={() => ui.openSettings('security')}>
				<span class="icon-[lucide--shield-alert] size-[18px] shrink-0"></span>
				<span class="flex-1">Verify this device</span>
				<span class="icon-[lucide--chevron-right] size-4 opacity-60"></span>
			</button>
		{/if}
	</div>
</aside>

{#if creating}
	<NewRoom kind={creating} onclose={() => (creating = false)} />
{/if}

{#if inviting}
	<NewRoom kind="invite" roomId={inviting} onclose={() => (inviting = undefined)} />
{/if}

{#if adding}
	{@const spaceId = adding}
	<Switcher
		placeholder="Add a room to {rooms.space(spaceId)?.name ?? 'this space'}"
		only="joined"
		exclude={(id) => !!rooms.space(spaceId)?.descendants.includes(id)}
		onclose={() => (adding = undefined)}
		onpick={(id) => {
			// The space first: `spaceId` follows `adding`, which closing clears.
			void addTo(spaceId, id);
			adding = undefined;
		}}
	/>
{/if}

<MoveToSpace {editable} />

<style>
	/* Search: one line, everything centred on it. 14px in, a 16px icon, 10px to the text. */
	.search {
		display: flex;
		align-items: center;
		gap: 10px;
		height: 40px;
		padding: 0 10px 0 14px;
		border-radius: 999px;
		background: var(--color-sunken);
		color: var(--color-subtle);
		transition: color 100ms;
	}
	.search:focus-within {
		color: var(--color-fg);
	}
	.search input {
		flex: 1;
		min-width: 0;
		height: 100%;
		padding: 0;
		background: transparent;
		font-size: 14.5px;
		line-height: 40px;
		color: var(--color-fg);
		outline: none;
	}
	.search input::placeholder {
		color: var(--color-subtle);
	}
	/* A 22px disc in a fingertip's 32px: the room around it is padding the disc's colour leaves out. */
	.search .clear {
		display: grid;
		place-items: center;
		width: 32px;
		height: 32px;
		margin: -5px;
		padding: 5px;
		background-clip: content-box;
		border-radius: 999px;
		color: var(--color-subtle);
		flex: none;
	}

	@media (hover: hover) {
		.search .clear:hover {
			background: var(--color-active);
			color: var(--color-fg);
		}
	}
</style>
