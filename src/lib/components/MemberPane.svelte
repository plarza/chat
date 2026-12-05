<script lang="ts">
	import { paneOut } from '#lib/client/motion.ts';
	import Empty from './Empty.svelte';
	import { slideAway, swipeBack } from '#lib/client/gestures.ts';
	import { narrow } from '#lib/client/device.ts';
	import type { Member } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { personMatches, session, shortName, ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import { openMenu, type MenuItem } from './Menu.svelte';
	import { membersOf } from './Composer.svelte';
	import { verifyUser } from './Verification.svelte';
	import { tip } from '#lib/client/tooltip.ts';
	import { toast } from './Toast.svelte';
	import { openProfile } from './ProfileCard.svelte';
	import { banMember, ignoreUser, removeMember, unignoreUser } from '#lib/client/actions.ts';
	import { people } from '#lib/client/people.svelte.ts';
	import PaneHeader from './PaneHeader.svelte';

	let { roomId }: { roomId: string } = $props();

	let members = $state.raw<Member[]>([]);
	let loading = $state(true);
	let perms = $state({ canInvite: false, canKick: false, canBan: false });
	let inviting = $state('');
	let showInvite = $state(false);
	let query = $state('');

	$effect(() => {
		loading = true;
		let live = true;
		membersOf(roomId).then((m) => {
			// Empty is how a failed load comes back: the refresh below keeps asking.
			if (!live || !m.length) return;
			members = m;
			loading = false;
		});
		// Refresh in the background: the cached list may be stale. Failed, it's asked again.
		const refresh = (wait: number) =>
			sdk
				.members(roomId)
				.then((m) => {
					if (!live) return;
					members = m;
					loading = false;
				})
				.catch(() => live && setTimeout(() => live && refresh(Math.min(wait * 2, 30_000)), wait));
		refresh(1000);
		sdk.permissions(roomId).then((p) => live && (perms = p)).catch(() => {});
		return () => (live = false);
	});

	const groups = $derived.by(() => {
		const q = query.trim().toLowerCase();
		const match = (m: Member) => personMatches(m.userId, m.displayName, q);
		const joined = members.filter((m) => m.membership === 'join' && match(m));
		const byName = (a: Member, b: Member) => (a.displayName ?? a.userId).localeCompare(b.displayName ?? b.userId);
		return [
			{ name: 'Admins', list: joined.filter((m) => m.role === 'admin').sort(byName) },
			{ name: 'Moderators', list: joined.filter((m) => m.role === 'moderator').sort(byName) },
			{ name: 'Members', list: joined.filter((m) => m.role === 'user').sort(byName) },
			{ name: 'Invited', list: members.filter((m) => m.membership === 'invite' && match(m)).sort(byName) }
		].filter((g) => g.list.length);
	});

	async function dm(userId: string) {
		const existing = await sdk.dmRoom(userId);
		const id = existing ?? (await sdk.createRoom({ isPublic: false, encrypted: true, invite: [userId], isDm: true }));
		ui.open(id, { place: 'chats' });
	}

	function menu(e: MouseEvent, m: Member) {
		const me = m.userId === session.value.userId;
		const items: MenuItem[] = [
			{ label: 'Copy user ID', icon: 'icon-[lucide--copy]', action: () => navigator.clipboard.writeText(m.userId) }
		];
		if (!me) {
			items.unshift({ label: 'Message', icon: 'icon-[lucide--message-circle]', action: () => dm(m.userId) });
			items.push({ label: 'Verify', icon: 'icon-[lucide--shield-check]', action: () => verifyUser(m.userId) });
			if (people.ignored.includes(m.userId)) items.push({ label: 'Unignore', icon: 'icon-[lucide--eye]', action: () => unignoreUser(m.userId, roomId) });
			else items.push({ label: 'Ignore', icon: 'icon-[lucide--eye-off]', action: () => ignoreUser(m.userId, roomId) });
			if (perms.canKick && m.membership === 'join') items.push({ label: 'Remove from room', icon: 'icon-[lucide--user-minus]', danger: true, separator: true, action: () => removeMember(roomId, m.userId) });
			if (perms.canBan) items.push({ label: 'Ban', icon: 'icon-[lucide--ban]', danger: true, action: () => banMember(roomId, m.userId) });
		}
		openMenu(e, items);
	}

	// Invite: search the user directory as you type; a full @user:server works too.
	let found = $state<{ userId: string; displayName?: string; avatarUrl?: string }[]>([]);
	/** The term the results are for: until they arrive, no "no one" message. */
	let searched = $state('');
	let searchTimer: ReturnType<typeof setTimeout>;
	$effect(() => {
		const q = inviting.trim();
		clearTimeout(searchTimer);
		if (q.length < 2) return void (found = []);
		searchTimer = setTimeout(async () => {
			const list: { userId: string; displayName?: string; avatarUrl?: string }[] = await sdk.searchUsers({ term: q, limit: 6 }).catch(() => []);
			if (/^@[^:]+:.+/.test(q) && !list.some((u) => u.userId === q)) list.unshift({ userId: q });
			found = list.filter((u) => !members.some((m) => m.userId === u.userId && (m.membership === 'join' || m.membership === 'invite')));
			searched = q;
		}, 200);
	});
	async function invite(userId: string) {
		try {
			await sdk.invite({ roomId, userId });
			toast(`Invited ${found.find((u) => u.userId === userId)?.displayName ?? shortName(userId)}`);
			inviting = '';
			showInvite = false;
			members = await sdk.members(roomId);
		} catch (e) {
			toast((e as Error).message, 'danger');
		}
	}

	let paneEl = $state<HTMLElement>();
	const closePane = () => ui.toggleMembers();
</script>

<aside bind:this={paneEl} use:swipeBack={{ enabled: narrow, onback: closePane }} out:paneOut class="pane animate-fade flex shrink-0 flex-col bg-sidebar max-xl:fixed max-xl:inset-y-0 max-xl:right-0 max-xl:z-30 max-xl:shadow-2xl max-xl:border-l max-xl:border-line" aria-label="Members">
	<!-- The left sidebar's grid: a 12px gutter, text from 24px, avatars inset 9px into their rows. -->
	<PaneHeader title="Members" count={members.filter((m) => m.membership === 'join').length || undefined} onback={() => slideAway(paneEl, closePane)} />

	{#if members.length > 8}
		<div class="px-[12px] pt-1">
			<label class="flex h-[40px] items-center gap-2 rounded-full bg-sunken pr-3 pl-3.5 text-subtle transition-colors focus-within:text-fg">
				<span class="icon-[lucide--search] size-4 shrink-0"></span>
				<input class="min-w-0 flex-1 bg-transparent text-[14.5px] text-fg outline-none placeholder:text-subtle" placeholder="Search members" bind:value={query} />
			</label>
		</div>
	{/if}

	<div class="scroll flex-1 px-[12px] pb-4">
		{#if query && !groups.length}<Empty icon="icon-[lucide--user-search]" title="No one called “{query.trim()}”" />{/if}
		{#if loading}
			{#each { length: 10 } as _, i (i)}
				<div class="flex h-[52px] items-center gap-3 pl-[9px]"><span class="size-9 shrink-0 animate-pulse rounded-full bg-hover"></span><span class="h-3 animate-pulse rounded-full bg-hover" style="width:{40 + ((i * 29) % 40)}%"></span></div>
			{/each}
		{/if}
		{#each groups as g (g.name)}
			<h3 class="label mt-4 mb-1 flex h-6 items-center gap-1.5 px-[12px] first-of-type:mt-2">{g.name}<span class="font-normal text-subtle tabular-nums">{g.list.length}</span></h3>
			<ul class="space-y-0.5">
				{#each g.list as m (m.userId)}
					<li style="content-visibility:auto;contain-intrinsic-size:auto 52px">
						<button class="row h-[52px] w-full gap-3 rounded-full pr-4 pl-[9px] {g.name === 'Invited' ? 'opacity-55' : ''}" onclick={(e) => openProfile(e, m.userId, roomId)} oncontextmenu={(e) => menu(e, m)}>
							<Avatar mxc={m.avatarUrl} name={m.displayName ?? m.userId} id={m.userId} size={36} presenceOf={g.name === 'Invited' ? undefined : m.userId} />
							<span class="min-w-0 flex-1 text-left">
								<span class="block truncate text-[15px] leading-5 font-medium tracking-[-0.01em] text-fg">{m.displayName ?? shortName(m.userId)}</span>
								{#if m.ambiguous}<span class="block truncate text-[12.5px] leading-4 text-subtle">{m.userId}</span>{/if}
							</span>
						</button>
					</li>
				{/each}
			</ul>
		{/each}
		{#if perms.canInvite && !loading && !query}
			<!-- Adding someone is the list's last row: the field opens in its place. -->
			{#if showInvite}
				<form class="animate-fade mt-2" onsubmit={(e) => (e.preventDefault(), found[0] && invite(found[0].userId))}>
					<!-- svelte-ignore a11y_autofocus -->
					<input
						class="h-[40px] w-full rounded-full bg-sunken px-4 text-[14.5px] text-fg outline-none placeholder:text-subtle focus:ring-2 focus:ring-accent/70"
						placeholder="Name or @user:server"
						bind:value={inviting}
						onkeydown={(e) => e.key === 'Escape' && ((showInvite = false), (inviting = ''))}
						onblur={() => !inviting && (showInvite = false)}
						autofocus
					/>
					{#if !found.length && searched && searched === inviting.trim()}
						<p class="animate-fade px-4 pt-2.5 text-[13px] leading-snug text-subtle">No results</p>
					{/if}
					{#each found as u (u.userId)}
						<button type="button" class="row mt-1 h-[52px] w-full gap-3 rounded-full pr-4 pl-[9px]" onclick={() => invite(u.userId)}>
							<Avatar mxc={u.avatarUrl} name={u.displayName ?? u.userId} id={u.userId} size={36} />
							<span class="min-w-0 flex-1 text-left">
								<span class="block truncate text-[15px] leading-5 font-medium">{u.displayName ?? shortName(u.userId)}</span>
								<span class="block truncate text-[12.5px] leading-4 text-subtle">{u.userId}</span>
							</span>
							<span class="text-[12.5px] font-medium text-accent">Invite</span>
						</button>
					{/each}
				</form>
			{:else}
				<button class="row mt-2 h-[52px] w-full gap-3 rounded-full pr-4 pl-[9px]" onclick={() => (showInvite = true)}>
					<span class="grid size-9 shrink-0 place-items-center rounded-full bg-sunken text-muted"><span class="icon-[lucide--plus] size-[17px]"></span></span>
					<span class="text-[15px] leading-5 font-medium tracking-[-0.01em]">Add people</span>
				</button>
			{/if}
		{/if}
	</div>
</aside>
