<script lang="ts">
	import { fromAction } from 'svelte/attachments';
	import Empty from './Empty.svelte';
	import type { RoomSummary } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { prepareNearby } from '#lib/client/nearby.ts';
	import { MessageSearch } from '#lib/client/search.svelte.ts';
	import SearchFooter from './SearchFooter.svelte';
	import { crypto, rooms, shortName, ui } from '#lib/client/state.svelte.ts';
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
	import { tip } from '#lib/client/tooltip.ts';
	import { short } from '#lib/client/format.ts';
	import SpaceRail from './SpaceRail.svelte';
	import { leftRooms } from './LeftRooms.svelte';
	import AccountSettings from './AccountSettings.svelte';
	import { touch } from '#lib/client/device.ts';
	import { tick } from 'svelte';
	import { adjacent, inboxGroups, lines, unreadState, type Line } from '#lib/client/inbox.ts';
	import { List, ListModel } from '#ui';
	import InboxRow from './InboxRow.svelte';

	let list = $state<ReturnType<typeof List<Line>>>();
	let filter = $state('');
	// With your settings open, the search finds settings instead of chats.
	let settingsQuery = $state('');
	const inSettings = $derived(!!ui.account);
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
		let current = true;
		sdk.editableSpaces().then((ids) => { if (current) editable = new Set(ids); }, () => {});
		return () => { current = false; };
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

	const sections = $derived(ui.place === 'chats'
		? inboxGroups(rooms.joined, rooms.invites, filter)
		: inboxGroups([], [], filter, rooms.categories(ui.place)));
	const inbox = $derived(lines(sections, filter.trim() ? {} : collapsed, messages?.hits));
	const model = new ListModel<Line>({ key: (l) => l.key });
	$effect.pre(() => model.set(inbox));

	/** The chats on screen: opening one of them is made ready. */
	let shown = $state.raw({ from: 0, to: 0 });
	$effect(() => {
		if (!rooms.loaded || inSettings || filter.trim()) return;
		const ids = new Set(inbox.slice(shown.from, shown.to).flatMap((l) => ('room' in l ? [l.room.id] : [])));
		return ids.size ? prepareNearby(ids) : undefined;
	});

	$effect(() => {
		void ui.place;
		void filter;
		list?.scrollTo('start');
	});

	export function step(down: boolean, unread: boolean) {
		if (!list || inSettings) return false;
		const next = adjacent(inbox, ui.roomId, down, unread);
		if (!next) return false;
		list.scrollTo(next.key);
		ui.open(next.room.id);
		return true;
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

<aside class="relative flex min-w-0 flex-1 flex-col bg-sidebar md:w-[344px] md:flex-none">
	<SpaceRail onspacemenu={spaceMenu} />

	<!-- Under the thumb on a phone. -->
	<div class="flex items-center gap-2 px-[12px] pt-[2px] pb-2 max-md:order-last max-md:border-t max-md:border-line max-md:pt-2 max-md:pb-[max(10px,env(safe-area-inset-bottom))]">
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
			<button class="grid size-10 shrink-0 place-items-center rounded-full bg-sunken text-muted transition-colors hover:text-fg" {@attach fromAction(tip, () => ('Close settings'))} aria-label="Close settings" onclick={() => (ui.account = undefined)}>
				<span class="icon-[lucide--x] size-[18px]"></span>
			</button>
		{:else}
			<button class="grid size-10 shrink-0 place-items-center rounded-full bg-sunken text-muted transition-colors hover:text-fg" {@attach fromAction(tip, () => ('New'))} aria-label="New" onclick={addMenu}>
				<span class="icon-[lucide--plus] size-[18px]"></span>
			</button>
		{/if}
	</div>

	{#if inSettings}
		<AccountSettings bind:this={settingsEl} query={settingsQuery} onpick={() => (settingsQuery = '')} />
	{:else}
	{#snippet nothing()}
		<div class="px-[12px]">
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

		</div>
	{/snippet}
	<div class="min-h-0 flex-1" data-room-count={inbox.filter((l) => 'room' in l).length}>
		<List bind:this={list} {model} label={title} estimate={(l) => ('head' in l ? 40 : 'hit' in l ? 80 : 62)} inset={{ end: footerH + 12 }} onvisible={(r) => (shown = r)} empty={nothing} class="h-full">
			{#snippet row(line: Line)}
				<div class="px-[12px]">
				{#if 'head' in line}
					<div class="flex h-10 items-end pb-0.5">
						{#if line.head.name}
							<button class="label group flex h-7 w-full items-center gap-1 px-[12px] hover:text-muted" aria-expanded={!line.collapsed} disabled={!!filter.trim()} onclick={() => (collapsed[line.head.id] = !line.collapsed)}>
								{line.head.name}
								<span class="icon-[lucide--chevron-down] size-3.5 opacity-0 transition group-hover:opacity-100 {line.collapsed ? '-rotate-90 opacity-100' : ''}"></span>
							</button>
						{/if}
					</div>
				{:else if 'room' in line}
					<div class={line.room.membership === 'invited' ? 'pb-1.5' : 'pb-0.5'} data-room-key={line.room.id}><InboxRow room={line.room} menu={roomMenu} /></div>
				{:else}
					{const h = $derived(line.hit)}
					{const room = $derived(rooms.get(h.roomId))}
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
				{/if}
				</div>
			{/snippet}
			{#snippet after()}
				{#if messages}<SearchFooter {messages} />{/if}
			{/snippet}
		</List>
	</div>

	{/if}

	<!-- Floats over the bottom of the list, which scrolls on beneath it. -->
	<div class="pointer-events-none absolute inset-x-0 bottom-0 max-md:bottom-[58px] flex flex-col gap-2 px-[12px] pb-[max(12px,env(safe-area-inset-bottom))] *:pointer-events-auto in-data-keyboard:pb-3" bind:clientHeight={footerH}>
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
	{const spaceId = $derived(adding)}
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
