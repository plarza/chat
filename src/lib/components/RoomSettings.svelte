<script lang="ts" module>
	import { AVATAR_SIDE, forProfile } from '#lib/client/image.ts';
	import { rooms as roomStore, ui, type SettingsTab } from '#lib/client/state.svelte.ts';
	export type RoomSettingsTab = 'home' | 'general' | 'access' | 'roles' | 'rooms' | 'emoji' | 'banned' | 'advanced';
	export const roomSettings = $state<{ roomId?: string; tab: RoomSettingsTab }>({ tab: 'home' });
	const PANE: Partial<Record<RoomSettingsTab, SettingsTab>> = { home: 'chat', general: 'room', advanced: 'room', access: 'access', roles: 'roles', banned: 'roles', emoji: 'room-emoji' };
	export function openRoomSettings(roomId: string, tab: RoomSettingsTab = 'home') {
		// The open room's settings live in the right sidebar; a space's, or another room's, take its place there.
		if (roomId === ui.roomId && PANE[tab] && !roomStore.get(roomId)?.isSpace) return ui.openSettings(PANE[tab]);
		ui.settingsTab = undefined;
		roomSettings.roomId = roomId;
		roomSettings.tab = tab;
	}
</script>

<script lang="ts">
	import type { Member } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { api, roomState, serverOf, setState, type StateEvent } from '#lib/client/api.ts';
	import { personMatches, rooms, session, shortName } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import { paneOut } from '#lib/client/motion.ts';
	import { slideAway, swipeBack } from '#lib/client/gestures.ts';
	import { narrow } from '#lib/client/device.ts';
	import Switcher from './Switcher.svelte';
	import Toggle from './Toggle.svelte';
	import { toast } from './Toast.svelte';
	import PackEditor from './PackEditor.svelte';
	import Select from './Select.svelte';
	import SettingsHeader from './SettingsHeader.svelte';
	import SettingsList from './SettingsList.svelte';
	import { leaveRoom } from '#lib/client/actions.ts';
	import { confirmAction } from '#lib/client/feedback.svelte.ts';
	import { emotes, ROOM_PACK } from '#lib/client/emotes.svelte.ts';

	let { embedded = false, roomId: fixed, show = [] }: { embedded?: boolean; roomId?: string; show?: RoomSettingsTab[] } = $props();
	const roomId = $derived(fixed ?? roomSettings.roomId!);
	const room = $derived(rooms.get(roomId));
	const close = () => (roomSettings.roomId = undefined);
	const at = $derived(roomSettings.tab);
	let paneEl = $state<HTMLElement>();
	const enc = encodeURIComponent;

	let events = $state.raw<StateEvent[]>([]);
	let members = $state.raw<Member[]>([]);
	let published = $state(false);
	let loaded = $state(false);

	async function load() {
		const id = roomId;
		const [s, m, dir] = await Promise.all([
			roomState(id),
			sdk.members(id).catch(() => []),
			api.get<{ visibility: string }>(`/_matrix/client/v3/directory/list/room/${enc(id)}`).catch(() => ({ visibility: 'private' }))
		]);
		if (id !== roomId) return;
		events = s;
		members = m;
		published = dir.visibility === 'public';
		loaded = true;
	}
	$effect(() => {
		void roomId;
		loaded = false;
		load().catch((e) => toast(e.message, 'danger'));
	});

	const get = (type: string, key = '') => events.find((e) => e.type === type && e.state_key === key)?.content ?? {};
	const isSpace = $derived(get('m.room.create').type === 'm.space');
	const pl = $derived(get('m.room.power_levels'));
	const me = $derived(session.value.userId ?? '');
	// From room version 12, creators outrank everyone and aren't listed in the power levels.
	const createEvent = $derived(events.find((e) => e.type === 'm.room.create'));
	const creators = $derived.by(() => {
		const v = String(createEvent?.content.room_version ?? '1');
		const modern = /hydra/.test(v) || (Number.isFinite(Number(v)) && Number(v) >= 12);
		return new Set(modern && createEvent ? [createEvent.sender, ...((createEvent.content.additional_creators as string[]) ?? [])] : []);
	});
	const levelOf = (userId: string): number => (creators.has(userId) ? Infinity : (pl.users?.[userId] ?? pl.users_default ?? 0));
	const myLevel = $derived(levelOf(me));
	const canSet = (type: string) => myLevel >= (pl.events?.[type] ?? pl.state_default ?? 50);
	const canEditDetails = $derived(canSet('m.room.name') || canSet('m.room.topic'));

	/** Write a state event, then reload from the server. */
	/** A state event as this pane shows it: changed here at once, put back if the server refuses. */
	function setHere(type: string, content: unknown, key = '') {
		const before = events;
		const old = events.find((e) => e.type === type && e.state_key === key);
		events = [...events.filter((e) => e !== old), { ...(old ?? {}), type, state_key: key, content } as StateEvent];
		return () => (events = before);
	}

	async function save(type: string, content: unknown, key = '', done?: string) {
		const undo = setHere(type, content, key);
		try {
			await setState(roomId, type, content, key);
			if (done) toast(done);
		} catch (e) {
			undo();
			toast((e as Error).message, 'danger');
		}
	}

	const tabs = $derived(
		[
			{ id: 'general', label: 'General', icon: 'icon-[lucide--settings]' },
			{ id: 'access', label: 'Access', icon: 'icon-[lucide--lock]' },
			isSpace ? { id: 'rooms', label: 'Rooms', icon: 'icon-[lucide--hash]' } : undefined,
			{ id: 'roles', label: 'Roles', icon: 'icon-[lucide--shield-check]' },
			{ id: 'emoji', label: 'Emoji', icon: 'icon-[lucide--smile-plus]' },
			{ id: 'banned', label: 'Banned', icon: 'icon-[lucide--ban]' },
			{ id: 'advanced', label: 'Advanced', icon: 'icon-[lucide--wrench]' }
		].filter((t) => !!t) as { id: RoomSettingsTab; label: string; icon: string }[]
	);

	// ---- general ----
	let name = $state('');
	let topic = $state('');
	let aliasLocal = $state('');
	$effect(() => {
		if (!loaded) return;
		name = get('m.room.name').name ?? '';
		topic = get('m.room.topic').topic ?? '';
		aliasLocal = '';
	});
	const alias = $derived(get('m.room.canonical_alias').alias as string | undefined);
	const myServer = $derived(serverOf(me));
	let avatarInput = $state<HTMLInputElement>();

	async function setAvatar(file: File) {
		try {
			const url = await sdk.uploadMedia(await forProfile(file, AVATAR_SIDE));
			await save('m.room.avatar', { url }, '', 'Avatar updated');
		} catch (e) {
			toast((e as Error).message, 'danger');
		}
	}

	async function setAlias() {
		const full = `#${aliasLocal.trim().replace(/^#/, '').replace(/:.*$/, '')}:${myServer}`;
		try {
			await api.put(`/_matrix/client/v3/directory/room/${enc(full)}`, { room_id: roomId }).catch((e) => {
				// Already ours is fine.
				if (!String(e.message).toLowerCase().includes('exists')) throw e;
			});
			const current = get('m.room.canonical_alias');
			await save('m.room.canonical_alias', { ...current, alias: full }, '', 'Address set');
		} catch (e) {
			toast((e as Error).message, 'danger');
		}
	}

	// ---- access ----
	const joinRule = $derived((get('m.room.join_rules').join_rule as string) ?? 'invite');
	const history = $derived((get('m.room.history_visibility').history_visibility as string) ?? 'shared');
	const encrypted = $derived(!!get('m.room.encryption').algorithm);
	/** Spaces this room is in: where "space members" can join from. */
	const parents = $derived(
		[...new Set([...events.filter((e) => e.type === 'm.space.parent' && e.content.via?.length).map((e) => e.state_key), ...rooms.topSpaces.filter((s) => s.descendants.includes(roomId)).map((s) => s.id)])]
	);
	let confirmEncrypt = $state(false);

	function setJoinRule(rule: string) {
		const content: Record<string, unknown> = { join_rule: rule };
		if (rule === 'restricted') content.allow = parents.map((id) => ({ type: 'm.room_membership', room_id: id }));
		void save('m.room.join_rules', content);
	}
	async function setPublished(on: boolean) {
		try {
			await api.put(`/_matrix/client/v3/directory/list/room/${enc(roomId)}`, { visibility: on ? 'public' : 'private' });
			published = on;
		} catch (e) {
			toast((e as Error).message, 'danger');
		}
	}

	// ---- roles ----
	const ROLES = [
		{ level: 100, label: 'Admin' },
		{ level: 50, label: 'Moderator' },
		{ level: 0, label: 'Member' }
	];
	const roleOptions = (current: number) =>
		current === Infinity ? [{ level: current, label: 'Owner' }] : ROLES.some((r) => r.level === current) ? ROLES : [...ROLES, { level: current, label: `Custom (${current})` }];
	const PERMS: { label: string; get: (p: any) => number; set: (p: any, v: number) => void }[] = [
		{ label: 'Send messages', get: (p) => p.events_default ?? 0, set: (p, v) => (p.events_default = v) },
		{ label: 'Invite people', get: (p) => p.invite ?? 0, set: (p, v) => (p.invite = v) },
		{ label: 'Remove people', get: (p) => p.kick ?? 50, set: (p, v) => (p.kick = v) },
		{ label: 'Ban people', get: (p) => p.ban ?? 50, set: (p, v) => (p.ban = v) },
		{ label: 'Delete others’ messages', get: (p) => p.redact ?? 50, set: (p, v) => (p.redact = v) },
		{ label: 'Pin messages', get: (p) => p.events?.['m.room.pinned_events'] ?? p.state_default ?? 50, set: (p, v) => ((p.events ??= {})['m.room.pinned_events'] = v) },
		{ label: 'Notify everyone', get: (p) => p.notifications?.room ?? 50, set: (p, v) => ((p.notifications ??= {}).room = v) },
		{ label: 'Change settings', get: (p) => p.state_default ?? 50, set: (p, v) => (p.state_default = v) },
		{ label: 'Change roles', get: (p) => p.events?.['m.room.power_levels'] ?? p.state_default ?? 50, set: (p, v) => ((p.events ??= {})['m.room.power_levels'] = v) }
	];
	const canEditRoles = $derived(canSet('m.room.power_levels'));
	let roleQuery = $state('');
	const people = $derived.by(() => {
		const q = roleQuery.trim().toLowerCase();
		return members
			.filter((m) => m.membership === 'join' && (q ? personMatches(m.userId, m.displayName, q) : levelOf(m.userId) > (pl.users_default ?? 0)))
			.sort((a, b) => levelOf(b.userId) - levelOf(a.userId) || (a.displayName ?? a.userId).localeCompare(b.displayName ?? b.userId));
	});
	function setUserLevel(userId: string, level: number) {
		const next = structuredClone($state.snapshot(pl)) as any;
		next.users ??= {};
		if (level === (next.users_default ?? 0)) delete next.users[userId];
		else next.users[userId] = level;
		void save('m.room.power_levels', next);
	}
	function setPerm(p: (typeof PERMS)[number], level: number) {
		const next = structuredClone($state.snapshot(pl)) as any;
		p.set(next, level);
		void save('m.room.power_levels', next);
	}

	// ---- rooms (spaces) ----
	const children = $derived(events.filter((e) => e.type === 'm.space.child' && e.content.via?.length).map((e) => e.state_key));
	let adding = $state(false);
	async function child(id: string, add: boolean) {
		const name = rooms.get(id)?.name ?? 'room';
		const undo = setHere('m.space.child', add ? { via: [id.split(':').slice(1).join(':')] } : {}, id);
		try {
			if (add) await sdk.addToSpace({ roomId: id, spaceId: roomId, move: true });
			else await sdk.removeFromSpace({ roomId: id, spaceId: roomId });
			toast(add ? `Added ${name}` : 'Removed from space');
		} catch (e) {
			undo();
			toast((e as Error).message, 'danger');
		}
	}

	// ---- banned ----
	const banned = $derived(events.filter((e) => e.type === 'm.room.member' && e.content.membership === 'ban'));
	async function unban(userId: string) {
		try {
			const undo = setHere('m.room.member', { membership: 'leave' }, userId);
			await api.post(`/_matrix/client/v3/rooms/${enc(roomId)}/unban`, { user_id: userId }).catch((e) => {
				undo();
				throw e;
			});
		} catch (e) {
			toast((e as Error).message, 'danger');
		}
	}

	const copy = (v: string) => navigator.clipboard.writeText(v).then(() => toast('Copied'));
</script>

{#snippet role(current: number, disabled: boolean, set: (level: number) => void)}
	<Select class="w-[124px]" value={current} {disabled} options={roleOptions(current).map((r) => ({ value: r.level, label: r.label, disabled: r.level > myLevel }))} onchange={set} />
{/snippet}

{#snippet choice(label: string, selected: boolean, disabled: boolean, pick: () => void)}
	<button class="setting w-full text-left disabled:cursor-default disabled:text-muted" {disabled} onclick={pick} aria-pressed={selected}>
		<span class="min-w-0 flex-1">{label}</span>
		{#if selected}<span class="icon-[lucide--check] size-[18px] shrink-0 text-accent"></span>{/if}
	</button>
{/snippet}

{#snippet emojiBody()}
					<div class="mt-6">
						<PackEditor
							content={get(ROOM_PACK)}
							editable={canSet(ROOM_PACK)}
							onsave={async (c) => {
								await setState(roomId, ROOM_PACK, { ...c, pack: { display_name: room?.name, ...c.pack } });
								await load();
								await emotes.loadRoom(roomId);
							}}
						/>
					</div>
					{#if Object.keys(get(ROOM_PACK).images ?? {}).length}
						<div class="settings-group mt-6">
							<label class="setting cursor-pointer">
								<span class="min-w-0">Use in all your rooms</span>
								<Toggle checked={emotes.enabled[roomId]?.[''] !== undefined} onchange={(on) => emotes.setEverywhere(roomId, '', on)} label="Use in all your rooms" />
							</label>
						</div>
					{/if}
{/snippet}

{#snippet body(tab: RoomSettingsTab)}
				{#if !loaded}
					<div class="flex justify-center py-20 text-subtle"><span class="icon-[lucide--loader-circle] size-5 animate-spin"></span></div>
				{:else if tab === 'general'}
					<h2 class="text-lg font-semibold tracking-tight">General</h2>
					<div class="mt-6 flex items-center gap-4">
						<button class="group relative {isSpace ? 'rounded-[30%]' : 'rounded-full'} disabled:cursor-default" aria-label="Change avatar" disabled={!canSet('m.room.avatar')} onclick={() => avatarInput?.click()}>
							<Avatar mxc={get('m.room.avatar').url} name={room?.name ?? '?'} id={roomId} size={64} shape={isSpace ? 'squircle' : 'circle'} />
							{#if canSet('m.room.avatar')}
								<span class="absolute inset-0 grid place-items-center {isSpace ? 'rounded-[30%]' : 'rounded-full'} bg-black/45 text-white opacity-0 transition-opacity group-hover:opacity-100"><span class="icon-[lucide--camera] size-5"></span></span>
							{/if}
						</button>
						<input bind:this={avatarInput} type="file" accept="image/*" hidden onchange={(e) => e.currentTarget.files?.[0] && setAvatar(e.currentTarget.files[0])} />
						{#if !canEditDetails}
							<!-- Nothing here you can change: the name and topic as text, not as greyed-out fields. -->
							<div class="min-w-0 flex-1">
								<p class="truncate text-[17px] font-semibold tracking-tight">{get('m.room.name').name || room?.name}</p>
								{#if get('m.room.topic').topic}<p class="mt-0.5 line-clamp-4 text-sm whitespace-pre-line text-muted">{get('m.room.topic').topic}</p>{/if}
							</div>
						{/if}
						{#if get('m.room.avatar').url && canSet('m.room.avatar')}
							<button class="btn-ghost" onclick={async () => (await confirmAction({ title: 'Remove the avatar?', action: 'Remove' })) && save('m.room.avatar', {}, '', 'Avatar removed')}>Remove</button>
						{/if}
					</div>

					{#if canEditDetails}
					<form
						class="mt-6 space-y-4"
						onsubmit={async (e) => {
							e.preventDefault();
							try {
								if (name !== (get('m.room.name').name ?? '')) await setState(roomId, 'm.room.name', { name: name.trim() });
								if (topic !== (get('m.room.topic').topic ?? '')) await setState(roomId, 'm.room.topic', { topic: topic.trim() });
								await load();
								toast('Saved');
							} catch (err) {
								toast((err as Error).message, 'danger');
							}
						}}
					>
						<label class="block">
							<span class="label mb-1.5 block">Name</span>
							<input class="field" bind:value={name} disabled={!canSet('m.room.name')} />
						</label>
						<label class="block">
							<span class="label mb-1.5 block">Topic</span>
							<textarea class="field h-24 resize-none py-2" bind:value={topic} disabled={!canSet('m.room.topic')}></textarea>
						</label>
						{#if name !== (get('m.room.name').name ?? '') || topic !== (get('m.room.topic').topic ?? '')}
							<div class="flex justify-end gap-2">
								<button type="button" class="btn-ghost" onclick={() => ((name = get('m.room.name').name ?? ''), (topic = get('m.room.topic').topic ?? ''))}>Cancel</button>
								<button class="btn-primary">Save</button>
							</div>
						{/if}
					</form>
					{/if}

					<p class="label mt-8 mb-2 px-1">Address</p>
					<div class="settings-group">
						{#if alias}
							<div class="setting">
								<span class="truncate">{alias}</span>
								<button class="icon-btn size-8" aria-label="Copy" onclick={() => copy(alias)}><span class="icon-[lucide--copy] size-4"></span></button>
							</div>
						{/if}
						{#if canSet('m.room.canonical_alias')}
							<form class="setting" onsubmit={(e) => (e.preventDefault(), setAlias())}>
								<span class="field flex min-w-0 flex-1 items-center focus-within:ring-2 focus-within:ring-accent">
									<span class="text-subtle">#</span>
									<input class="min-w-0 flex-1 bg-transparent px-0.5 text-[15px] outline-none" bind:value={aliasLocal} placeholder={alias ? 'new-address' : 'room-name'} spellcheck="false" />
									<span class="shrink-0 text-subtle">:{myServer}</span>
								</span>
								<button class="btn-soft" disabled={!aliasLocal.trim()}>{alias ? 'Change' : 'Set'}</button>
							</form>
						{/if}
					</div>
				{:else if tab === 'access'}
					<h2 class="text-lg font-semibold tracking-tight">Access</h2>
					{@const canJoinRule = canSet('m.room.join_rules')}
					<p class="label mt-6 mb-2 px-1">Who can join</p>
					<div class="settings-group">
						{@render choice('Invited people', joinRule === 'invite', !canJoinRule, () => setJoinRule('invite'))}
						{#if parents.length}
							{@render choice(`Members of ${parents.map((id) => rooms.get(id)?.name ?? 'its space').join(', ')}`, joinRule === 'restricted', !canJoinRule, () => setJoinRule('restricted'))}
						{/if}
						{@render choice('Anyone with the address', joinRule === 'public', !canJoinRule, () => setJoinRule('public'))}
					</div>
					{#if joinRule === 'public'}
						<div class="settings-group mt-3">
							<label class="setting {canJoinRule ? 'cursor-pointer' : ''}">
								<span>List in the room directory</span>
								<Toggle checked={published} onchange={setPublished} label="List in the room directory" disabled={!canJoinRule} />
							</label>
						</div>
					{/if}

					{#if !isSpace}
						{@const canHistory = canSet('m.room.history_visibility')}
						<p class="label mt-8 mb-2 px-1">Who can read history</p>
						<div class="settings-group">
							{@render choice('Members', history === 'shared', !canHistory, () => save('m.room.history_visibility', { history_visibility: 'shared' }))}
							{@render choice('Members, since they were invited', history === 'invited', !canHistory, () => save('m.room.history_visibility', { history_visibility: 'invited' }))}
							{@render choice('Members, since they joined', history === 'joined', !canHistory, () => save('m.room.history_visibility', { history_visibility: 'joined' }))}
							{@render choice('Anyone', history === 'world_readable', !canHistory, () => save('m.room.history_visibility', { history_visibility: 'world_readable' }))}
						</div>

						<p class="label mt-8 mb-2 px-1">Encryption</p>
						<div class="settings-group">
							<div class="setting">
								<span class="min-w-0">End-to-end encryption</span>
								{#if encrypted}
									<span class="text-sm text-success">On</span>
								{:else if confirmEncrypt}
									<span class="flex gap-1.5">
										<button class="btn-ghost" onclick={() => (confirmEncrypt = false)}>Cancel</button>
										<button class="btn-primary" onclick={() => ((confirmEncrypt = false), save('m.room.encryption', { algorithm: 'm.megolm.v1.aes-sha2' }, '', 'Encryption on'))}>Turn on</button>
									</span>
								{:else}
									<button class="btn-soft" disabled={!canSet('m.room.encryption')} onclick={() => (confirmEncrypt = true)}>Turn on</button>
								{/if}
							</div>
						</div>
					{/if}
				{:else if tab === 'rooms'}
					<div class="flex items-center justify-between">
						<h2 class="text-lg font-semibold tracking-tight">Rooms</h2>
						{#if canSet('m.space.child')}
							<button class="btn-soft" onclick={() => (adding = true)}><span class="icon-[lucide--plus] size-4"></span>Add room</button>
						{/if}
					</div>
					<div class="settings-group mt-6">
						{#each children as id (id)}
							{@const r = rooms.get(id)}
							<div class="setting">
								<span class="flex min-w-0 items-center gap-3">
									<Avatar mxc={r?.avatarUrl} name={r?.name ?? id} {id} size={32} shape={r?.isSpace ? 'squircle' : 'circle'} />
									<span class="min-w-0">
										<span class="block truncate">{r?.name ?? id}</span>
										{#if !r}<span class="block text-sm text-muted">Not joined</span>{/if}
									</span>
								</span>
								{#if canSet('m.space.child')}
									<button class="btn-ghost shrink-0" onclick={async () => (await confirmAction({ title: `Remove ${r?.name ?? 'this room'} from the space?`, body: 'The room stays; it just won’t be listed here.', action: 'Remove' })) && child(id, false)}>Remove</button>
								{/if}
							</div>
						{:else}
							<p class="px-4 py-8 text-center text-sm text-subtle">No rooms yet</p>
						{/each}
					</div>
				{:else if tab === 'roles'}
					<h2 class="text-lg font-semibold tracking-tight">Roles</h2>
					<p class="label mt-6 mb-2 px-1">People</p>
					<div class="settings-group">
						<label class="setting">
							<span class="icon-[lucide--search] size-4 shrink-0 text-subtle"></span>
							<input class="min-w-0 flex-1 bg-transparent text-[15px] outline-none placeholder:text-subtle" placeholder="Find someone to change their role" bind:value={roleQuery} />
						</label>
						{#each people as m (m.userId)}
							{@const lvl = levelOf(m.userId)}
							<div class="setting">
								<span class="flex min-w-0 items-center gap-3">
									<Avatar mxc={m.avatarUrl} name={m.displayName ?? m.userId} id={m.userId} size={32} />
									<span class="min-w-0">
										<span class="block truncate">{m.displayName ?? shortName(m.userId)}</span>
										<span class="block truncate text-sm text-muted">{m.userId}</span>
									</span>
								</span>
								{@render role(lvl, !canEditRoles || lvl === Infinity || (lvl >= myLevel && m.userId !== me), (v) => setUserLevel(m.userId, v))}
							</div>
						{:else}
							<p class="px-4 py-6 text-center text-sm text-subtle">No matches</p>
						{/each}
					</div>

					<p class="label mt-8 mb-2 px-1">Who can</p>
					<div class="settings-group">
						{#each PERMS as p (p.label)}
							<div class="setting">
								<span>{p.label}</span>
								{@render role(p.get(pl), !canEditRoles || p.get(pl) > myLevel, (v) => setPerm(p, v))}
							</div>
						{/each}
					</div>
				{:else if tab === 'emoji'}
					<h2 class="text-lg font-semibold tracking-tight">Emoji</h2>
					{@render emojiBody()}
				{:else if tab === 'banned'}
					{#if banned.length || !embedded}
					<h2 class="text-lg font-semibold tracking-tight">Banned</h2>
					<div class="settings-group mt-6">
						{#each banned as b (b.state_key)}
							<div class="setting">
								<span class="min-w-0">
									<span class="block truncate">{b.state_key}</span>
									{#if b.content.reason}<span class="block truncate text-sm text-muted">{b.content.reason}</span>{/if}
								</span>
								{#if myLevel >= (pl.ban ?? 50)}<button class="btn-soft shrink-0" onclick={() => unban(b.state_key)}>Unban</button>{/if}
							</div>
						{:else}
							<p class="px-4 py-8 text-center text-sm text-subtle">Nobody is banned</p>
						{/each}
					</div>
					{/if}
				{:else}
					<h2 class="text-lg font-semibold tracking-tight">Advanced</h2>
					<div class="settings-group mt-6">
						<div class="setting">
							<span class="shrink-0 whitespace-nowrap">{isSpace ? 'Space' : 'Room'} ID</span>
							<span class="flex min-w-0 items-center gap-1">
								<span class="truncate font-mono text-[13px] text-muted">{roomId}</span>
								<button class="icon-btn size-7 shrink-0" aria-label="Copy" onclick={() => copy(roomId)}><span class="icon-[lucide--copy] size-3.5"></span></button>
							</span>
						</div>
					</div>
					<div class="settings-group mt-6">
						<button class="setting w-full text-left text-danger" onclick={() => leaveRoom(roomId, close)}>Leave {isSpace ? 'space' : 'room'}</button>
					</div>
				{/if}
{/snippet}

{#if embedded}
	<!-- In the right sidebar: the chosen sections stacked, without the dialog's own nav. -->
	{#if !loaded}
		<div class="flex justify-center py-20 text-subtle"><span class="icon-[lucide--loader-circle] size-5 animate-spin"></span></div>
	{:else}
		{#each show as t (t)}<section class="settings-embedded">{@render body(t)}</section>{/each}
	{/if}
{:else}
<aside bind:this={paneEl} use:swipeBack={{ enabled: narrow, onback: close }} out:paneOut class="pane room-settings animate-fade flex shrink-0 flex-col bg-sidebar" aria-label="Settings">
		<SettingsHeader title={at === 'home' ? (isSpace || room?.isSpace ? 'Space settings' : 'Chat settings') : (tabs.find((t) => t.id === at)?.label ?? '')} onback={at === 'home' ? (narrow() ? () => slideAway(paneEl, close) : undefined) : () => (roomSettings.tab = 'home')} onclose={narrow() ? undefined : close} />
		<div class="settings-pane scroll min-h-0 flex-1 px-4 pb-8">
			{#key at}
				<div class="section">
					{#if at === 'home'}
						<div class="flex flex-col items-center gap-2.5 pt-2 pb-6 text-center">
							<Avatar mxc={room?.avatarUrl} name={room?.name ?? '?'} id={roomId} size={88} shape={room?.isSpace ? 'squircle' : 'circle'} />
							<p class="text-[22px] leading-tight font-bold tracking-[-0.02em]">{room?.name}</p>
						</div>
						<SettingsList items={tabs.map((t) => ({ id: t.id, label: t.label, icon: t.icon, run: () => (roomSettings.tab = t.id) }))} />
					{:else}
						<section class="settings-embedded">{@render body(at)}</section>
					{/if}
				</div>
			{/key}
		</div>
</aside>
{/if}

{#if adding}
	<Switcher
		placeholder="Add a room to this space"
		only="joined"
		exclude={(id) => children.includes(id)}
		onclose={() => (adding = false)}
		onpick={(id) => {
			adding = false;
			void child(id, true);
		}}
	/>
{/if}
