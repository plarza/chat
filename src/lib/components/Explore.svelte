<script lang="ts" module>
	/** Browse a server's public rooms, or a space's rooms (`spaceId`). */
	export const explore = $state<{ open: boolean; spaceId?: string }>({ open: false });
	export function openExplore(spaceId?: string) {
		explore.spaceId = spaceId;
		explore.open = true;
	}
</script>

<script lang="ts">
	import type { SpaceChild } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { api, serverOf } from '#lib/client/api.ts';
	import { rooms, session, ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import Dialog from './Dialog.svelte';
	import { toast } from './Toast.svelte';

	interface Found {
		id: string;
		name: string;
		alias?: string;
		topic?: string;
		avatarUrl?: string;
		members: number;
		isSpace: boolean;
		via?: string[];
	}

	const close = () => (explore.open = false);
	const space = $derived(explore.spaceId ? rooms.get(explore.spaceId) : undefined);

	let query = $state('');
	let server = $state(serverOf(session.value.userId ?? ''));
	let serverInput = $state('');
	let results = $state.raw<Found[]>([]);
	let next = $state<string>();
	let loading = $state(false);
	let error = $state<string>();
	let joining = $state<string>();

	/** Counts searches, so a slow answer to an older one can't replace a newer one's. */
	let asked = 0;
	async function search(more = false) {
		const n = ++asked;
		loading = true;
		error = undefined;
		try {
			if (explore.spaceId) {
				const kids: SpaceChild[] = await sdk.spaceChildren(explore.spaceId);
				if (n !== asked) return;
				const q = query.trim().toLowerCase();
				results = kids
					.filter((k) => !q || k.name.toLowerCase().includes(q) || k.topic?.toLowerCase().includes(q))
					.map((k) => ({ id: k.id, name: k.name, topic: k.topic, avatarUrl: k.avatarUrl, members: k.memberCount, isSpace: k.isSpace, via: k.via }));
				next = undefined;
				return;
			}
			const own = server === serverOf(session.value.userId ?? '');
			const res = await api.post<{ chunk: any[]; next_batch?: string }>(`/_matrix/client/v3/publicRooms${own ? '' : `?server=${encodeURIComponent(server)}`}`, {
				limit: 30,
				since: more ? next : undefined,
				filter: query.trim() ? { generic_search_term: query.trim() } : undefined
			});
			if (n !== asked) return;
			const page = res.chunk.map(
				(r): Found => ({
					id: r.room_id,
					name: r.name ?? r.canonical_alias ?? r.room_id,
					alias: r.canonical_alias,
					topic: r.topic,
					avatarUrl: r.avatar_url,
					members: r.num_joined_members ?? 0,
					isSpace: r.room_type === 'm.space',
					via: [server]
				})
			);
			results = more ? [...results, ...page] : page;
			next = res.next_batch;
		} catch (e) {
			if (n !== asked) return;
			error = (e as Error).message;
			if (!more) results = [];
		} finally {
			if (n === asked) loading = false;
		}
	}

	let timer: ReturnType<typeof setTimeout>;
	$effect(() => {
		void query;
		void server;
		void explore.spaceId;
		clearTimeout(timer);
		timer = setTimeout(() => search(), 250);
		return () => clearTimeout(timer);
	});

	async function join(r: Found) {
		const existing = rooms.get(r.id);
		if (existing?.membership === 'joined') return open(r);
		joining = r.id;
		try {
			const id = await sdk.joinRoom({ idOrAlias: r.alias ?? r.id, via: r.via });
			if (r.isSpace) ui.go(id);
			else ui.reveal(id);
			close();
		} catch (e) {
			toast((e as Error).message, 'danger');
		} finally {
			joining = undefined;
		}
	}
	function open(r: Found) {
		if (r.isSpace) ui.go(r.id);
		else ui.reveal(r.id);
		close();
	}
</script>

<Dialog title={space ? `Explore ${space.name}` : 'Explore rooms'} onclose={close} width={600}>
	<div class="flex gap-2">
		<label class="flex h-10 min-w-0 flex-1 items-center gap-2 rounded-full bg-sunken pr-3 pl-3.5 text-subtle transition-colors focus-within:text-fg">
			<span class="icon-[lucide--search] size-4 shrink-0"></span>
			<!-- svelte-ignore a11y_autofocus -->
			<input class="min-w-0 flex-1 bg-transparent text-[15px] text-fg outline-none placeholder:text-subtle" placeholder="Search" bind:value={query} autofocus />
		</label>
		{#if !explore.spaceId}
			<form class="flex h-10 w-44 items-center gap-1.5 rounded-full bg-sunken px-3.5 transition-shadow focus-within:ring-2 focus-within:ring-accent" onsubmit={(e) => (e.preventDefault(), serverInput.trim() && (server = serverInput.trim()))}>
				<span class="icon-[lucide--server] size-4 shrink-0 text-subtle"></span>
				<input class="min-w-0 flex-1 bg-transparent text-sm outline-none placeholder:text-fg" placeholder={server} bind:value={serverInput} spellcheck="false" aria-label="Server" />
			</form>
		{/if}
	</div>

	<ul class="mt-3 min-h-60">
		{#each results as r (r.id)}
			{const joined = $derived(rooms.get(r.id)?.membership === 'joined')}
			<li class="flex items-center gap-3 rounded-[20px] px-2.5 py-2.5 transition-colors duration-75 hover:bg-hover">
				<Avatar mxc={r.avatarUrl} name={r.name} id={r.id} size={40} shape={r.isSpace ? 'squircle' : 'circle'} />
				<span class="min-w-0 flex-1">
					<span class="flex items-center gap-1.5">
						<span class="truncate font-medium">{r.name}</span>
						{#if r.isSpace}<span class="pill h-5 shrink-0 bg-raised px-1.5 text-[11px] text-muted">Space</span>{/if}
					</span>
					<span class="block truncate text-sm text-muted">
						{[`${r.members} ${r.members === 1 ? 'member' : 'members'}`, r.alias, r.topic].filter(Boolean).join(' · ')}
					</span>
				</span>
				<button class={joined ? 'btn-ghost shrink-0' : 'btn-soft shrink-0'} disabled={joining === r.id} onclick={() => (joined ? open(r) : join(r))}>
					{#if joining === r.id}<span class="icon-[lucide--loader-circle] size-4 animate-spin"></span>{/if}
					{joined ? 'Open' : 'Join'}
				</button>
			</li>
		{:else}
			{#if !loading}<li class="py-16 text-center text-sm text-subtle">{error ?? 'No rooms found'}</li>{/if}
		{/each}
		{#if loading && !results.length}
			<li class="flex justify-center py-16 text-subtle"><span class="icon-[lucide--loader-circle] size-5 animate-spin"></span></li>
		{/if}
	</ul>
	{#if next && !explore.spaceId}
		<button class="btn-soft mt-2 w-full" disabled={loading} onclick={() => search(true)}>More</button>
	{/if}
</Dialog>
