<script lang="ts">
	import type { Member } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { session, shortName, ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import { openMenu, type MenuItem } from './Menu.svelte';
	import { membersOf } from './Composer.svelte';
	import { verifyUser } from './Verification.svelte';

	let { roomId }: { roomId: string } = $props();

	let members = $state.raw<Member[]>([]);
	let loading = $state(true);
	let perms = $state({ canInvite: false, canKick: false, canBan: false });
	let inviting = $state('');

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
		const joined = members.filter((m) => m.membership === 'join');
		const byName = (a: Member, b: Member) => (a.displayName ?? a.userId).localeCompare(b.displayName ?? b.userId);
		return [
			{ name: 'Admins', list: joined.filter((m) => m.role === 'admin').sort(byName) },
			{ name: 'Moderators', list: joined.filter((m) => m.role === 'moderator').sort(byName) },
			{ name: 'Members', list: joined.filter((m) => m.role === 'user').sort(byName) },
			{ name: 'Invited', list: members.filter((m) => m.membership === 'invite').sort(byName) }
		].filter((g) => g.list.length);
	});

	async function dm(userId: string) {
		const existing = await sdk.dmRoom(userId);
		const id = existing ?? (await sdk.createRoom({ isPublic: false, encrypted: true, invite: [userId], isDm: true }));
		ui.open(id, { place: 'dms' });
	}

	function menu(e: MouseEvent, m: Member) {
		const me = m.userId === session.value.userId;
		const items: MenuItem[] = [
			{ label: 'Copy user ID', icon: 'icon-[lucide--copy]', action: () => navigator.clipboard.writeText(m.userId) }
		];
		if (!me) {
			items.unshift({ label: 'Message', icon: 'icon-[lucide--message-circle]', action: () => dm(m.userId) });
			items.push({ label: 'Verify', icon: 'icon-[lucide--shield-check]', action: () => verifyUser(m.userId) });
			if (perms.canKick && m.membership === 'join') items.push({ label: 'Remove from room', icon: 'icon-[lucide--user-minus]', danger: true, separator: true, action: () => sdk.kick({ roomId, userId: m.userId }) });
			if (perms.canBan) items.push({ label: 'Ban', icon: 'icon-[lucide--ban]', danger: true, action: () => sdk.ban({ roomId, userId: m.userId }) });
		}
		openMenu(e, items);
	}

	async function invite(e: SubmitEvent) {
		e.preventDefault();
		const id = inviting.trim();
		if (!/^@[^:]+:.+/.test(id)) return;
		await sdk.invite({ roomId, userId: id });
		inviting = '';
		members = await sdk.members(roomId);
	}
</script>

<aside class="scroll hidden w-[240px] shrink-0 bg-sidebar px-2 pb-4 xl:block" aria-label="Members">
	{#if perms.canInvite}
		<form class="sticky top-0 z-10 bg-sidebar pt-3 pb-1" onsubmit={invite}>
			<label class="flex h-8 items-center gap-2 rounded-md bg-rail px-2.5 text-sm text-subtle focus-within:text-fg">
				<span class="icon-[lucide--user-plus] size-4 shrink-0"></span>
				<input class="min-w-0 flex-1 bg-transparent text-fg outline-none placeholder:text-subtle" placeholder="Invite @user:server" bind:value={inviting} />
			</label>
		</form>
	{/if}
	{#if loading}
		{#each { length: 10 } as _, i (i)}
			<div class="mx-2 my-3 flex items-center gap-3"><span class="size-8 animate-pulse rounded-full bg-hover"></span><span class="h-3 animate-pulse rounded bg-hover" style="width:{40 + ((i * 29) % 40)}%"></span></div>
		{/each}
	{/if}
	{#each groups as g (g.name)}
		<h3 class="label mt-5 mb-1 px-2">{g.name} — {g.list.length}</h3>
		<ul class="space-y-px">
			{#each g.list as m (m.userId)}
				<li style="content-visibility:auto;contain-intrinsic-size:auto 42px">
					<button class="row h-[42px] w-full {g.name === 'Invited' ? 'opacity-60' : ''}" onclick={(e) => menu(e, m)} oncontextmenu={(e) => menu(e, m)}>
						<Avatar mxc={m.avatarUrl} name={m.displayName ?? m.userId} id={m.userId} size={32} />
						<span class="min-w-0 flex-1 text-left">
							<span class="block truncate text-[15px] {m.role === 'admin' ? 'text-accent' : 'text-fg/90'}">{m.displayName ?? shortName(m.userId)}</span>
							{#if m.ambiguous}<span class="block truncate text-xs text-subtle">{m.userId}</span>{/if}
						</span>
					</button>
				</li>
			{/each}
		</ul>
	{/each}
</aside>
