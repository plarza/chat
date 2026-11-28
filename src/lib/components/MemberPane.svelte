<script lang="ts">
	import { slideAway, swipeBack } from '#lib/client/gestures.ts';
	import { narrow } from '#lib/client/native.ts';
	import type { Member } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { session, shortName, ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import { openMenu, type MenuItem } from './Menu.svelte';
	import { membersOf } from './Composer.svelte';
	import { verifyUser } from './Verification.svelte';
	import { tip } from '#lib/client/tooltip.ts';
	import { toast } from './Toast.svelte';
	import { openProfile } from './ProfileCard.svelte';
	import { banMember, ignoreUser, removeMember, unignoreUser } from '#lib/client/actions.ts';
	import { people } from '#lib/client/people.svelte.ts';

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
			if (!live) return;
			members = m;
			loading = false;
		});
		// Refresh in the background: the cached list may be stale.
		sdk.members(roomId).then((m) => live && (members = m)).catch(() => {});
		sdk.permissions(roomId).then((p) => live && (perms = p)).catch(() => {});
		return () => (live = false);
	});

	const groups = $derived.by(() => {
		const q = query.trim().toLowerCase();
		const match = (m: Member) => !q || m.userId.toLowerCase().includes(q) || !!m.displayName?.toLowerCase().includes(q);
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
	let searchTimer: ReturnType<typeof setTimeout>;
	$effect(() => {
		const q = inviting.trim();
		clearTimeout(searchTimer);
		if (q.length < 2) return void (found = []);
		searchTimer = setTimeout(async () => {
			const list: { userId: string; displayName?: string; avatarUrl?: string }[] = await sdk.searchUsers({ term: q, limit: 6 }).catch(() => []);
			if (/^@[^:]+:.+/.test(q) && !list.some((u) => u.userId === q)) list.unshift({ userId: q });
			found = list.filter((u) => !members.some((m) => m.userId === u.userId && (m.membership === 'join' || m.membership === 'invite')));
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

<aside bind:this={paneEl} use:swipeBack={{ enabled: narrow, onback: closePane }} class="pane animate-fade flex w-[260px] shrink-0 flex-col bg-sidebar max-xl:fixed max-xl:inset-y-0 max-xl:right-0 max-xl:z-30 max-xl:shadow-2xl max-xl:border-l max-xl:border-line" aria-label="Members">
	<header class="flex h-14 shrink-0 items-center gap-1 border-b border-line pr-2 pl-4">
		<button class="icon-btn -ml-3 w-8 md:hidden" aria-label="Back" onclick={() => slideAway(paneEl, closePane)}><span class="icon-[lucide--chevron-left] size-7 text-accent"></span></button>
		<h2 class="flex-1 text-[15px] font-semibold">Members <span class="font-normal text-subtle tabular-nums">{members.filter((m) => m.membership === 'join').length || ''}</span></h2>
		{#if perms.canInvite}
			<button class="icon-btn" use:tip={{ text: 'Invite', side: 'bottom' }} aria-label="Invite" aria-pressed={showInvite} onclick={() => (showInvite = !showInvite)}>
				<span class="icon-[lucide--user-plus] size-[18px]"></span>
			</button>
		{/if}
		<button class="icon-btn xl:hidden max-md:hidden" aria-label="Close members" onclick={() => ui.toggleMembers()}><span class="icon-[lucide--x] size-[18px]"></span></button>
	</header>
	{#if showInvite}
		<form class="animate-fade border-b border-line p-2" onsubmit={(e) => (e.preventDefault(), found[0] && invite(found[0].userId))}>
			<!-- svelte-ignore a11y_autofocus -->
			<input class="field h-9 text-sm" placeholder="Name or @user:server" bind:value={inviting} autofocus />
			{#each found as u (u.userId)}
				<button type="button" class="row mt-1 h-11 w-full gap-2.5 px-2" onclick={() => invite(u.userId)}>
					<Avatar mxc={u.avatarUrl} name={u.displayName ?? u.userId} id={u.userId} size={28} />
					<span class="min-w-0 flex-1 text-left leading-tight">
						<span class="block truncate text-sm">{u.displayName ?? shortName(u.userId)}</span>
						<span class="block truncate text-xs text-subtle">{u.userId}</span>
					</span>
					<span class="text-xs font-medium text-accent">Invite</span>
				</button>
			{/each}
		</form>
	{/if}

	{#if members.length > 8}
		<div class="px-2.5 pt-2.5">
			<label class="flex h-9 items-center gap-2 rounded-lg bg-hover px-3 text-subtle transition-colors focus-within:bg-active focus-within:text-fg">
				<span class="icon-[lucide--search] size-4 shrink-0"></span>
				<input class="min-w-0 flex-1 bg-transparent text-sm text-fg outline-none placeholder:text-subtle" placeholder="Search" bind:value={query} />
			</label>
		</div>
	{/if}

	<div class="scroll flex-1 px-2 pb-4">
		{#if query && !groups.length}<p class="px-3 py-10 text-center text-sm text-subtle">No matches</p>{/if}
		{#if loading}
			{#each { length: 10 } as _, i (i)}
				<div class="flex h-11 items-center gap-3 px-2.5"><span class="size-8 animate-pulse rounded-full bg-hover"></span><span class="h-3 animate-pulse rounded bg-hover" style="width:{40 + ((i * 29) % 40)}%"></span></div>
			{/each}
		{/if}
		{#each groups as g (g.name)}
			<h3 class="label mt-4 mb-1 px-2.5">{g.name}</h3>
			<ul class="space-y-px">
				{#each g.list as m (m.userId)}
					<li style="content-visibility:auto;contain-intrinsic-size:auto 44px">
						<button class="row h-11 w-full gap-3 px-2.5 {g.name === 'Invited' ? 'opacity-55' : ''}" onclick={(e) => openProfile(e, m.userId, roomId)} oncontextmenu={(e) => menu(e, m)}>
							<Avatar mxc={m.avatarUrl} name={m.displayName ?? m.userId} id={m.userId} size={32} presence={g.name === 'Invited' ? undefined : people.presence(m.userId)} />
							<span class="min-w-0 flex-1 text-left">
								<span class="block truncate text-[15px] text-fg/90">{m.displayName ?? shortName(m.userId)}</span>
								{#if m.ambiguous}<span class="block truncate text-xs text-subtle">{m.userId}</span>{/if}
							</span>
						</button>
					</li>
				{/each}
			</ul>
		{/each}
	</div>
</aside>
