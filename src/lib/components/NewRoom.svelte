<script lang="ts">
	import { sdk } from '#lib/client/bridge.ts';
	import { ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import Dialog from './Dialog.svelte';

	let { kind, onclose }: { kind: 'room' | 'dm'; onclose: () => void } = $props();

	let name = $state('');
	let topic = $state('');
	let isPublic = $state(false);
	let query = $state('');
	let results = $state<{ userId: string; displayName?: string; avatarUrl?: string }[]>([]);
	let picked = $state<{ userId: string; displayName?: string; avatarUrl?: string }[]>([]);
	let busy = $state(false);
	let error = $state<string>();
	let alias = $state('');

	let timer: ReturnType<typeof setTimeout>;
	$effect(() => {
		const q = query.trim();
		clearTimeout(timer);
		if (q.length < 2) {
			results = [];
			return;
		}
		timer = setTimeout(async () => {
			try {
				const found = await sdk.searchUsers({ term: q, limit: 8 });
				// Let people type a full user id even if the directory doesn't know it.
				if (/^@[^:]+:.+/.test(q) && !found.some((u) => u.userId === q)) found.unshift({ userId: q });
				results = found;
			} catch {
				results = /^@[^:]+:.+/.test(q) ? [{ userId: q }] : [];
			}
		}, 200);
	});

	async function create() {
		busy = true;
		error = undefined;
		try {
			if (kind === 'dm' && picked.length === 1) {
				const existing = await sdk.dmRoom(picked[0].userId);
				if (existing) {
					ui.open(existing, { place: 'dms' });
					return onclose();
				}
			}
			const id = await sdk.createRoom({
				name: kind === 'room' ? name.trim() || undefined : undefined,
				topic: topic.trim() || undefined,
				isPublic: kind === 'room' && isPublic,
				encrypted: !(kind === 'room' && isPublic),
				invite: picked.map((p) => p.userId),
				isDm: kind === 'dm',
				spaceId: ui.place !== 'home' && ui.place !== 'dms' ? ui.place : undefined
			});
			ui.open(id);
			onclose();
		} catch (e) {
			error = (e as Error).message;
		} finally {
			busy = false;
		}
	}

	async function join() {
		busy = true;
		error = undefined;
		try {
			const id = await sdk.joinRoom({ idOrAlias: alias.trim() });
			ui.reveal(id);
			onclose();
		} catch (e) {
			error = (e as Error).message;
		} finally {
			busy = false;
		}
	}
</script>

<Dialog title={kind === 'dm' ? 'New message' : 'New room'} {onclose}>
	<div class="space-y-4">
		{#if kind === 'room'}
			<label class="block">
				<span class="mb-1.5 block text-sm text-muted">Name</span>
				<input class="field" bind:value={name} placeholder="general" />
			</label>
			<label class="block">
				<span class="mb-1.5 block text-sm text-muted">Topic <span class="text-subtle">(optional)</span></span>
				<input class="field" bind:value={topic} />
			</label>
			<label class="flex items-center justify-between gap-3 rounded-md bg-raised px-3 py-2.5">
				<span>
					<span class="block text-sm font-medium">Public room</span>
					<span class="block text-xs text-muted">Anyone can find and join. Public rooms aren't encrypted.</span>
				</span>
				<input type="checkbox" class="size-4 accent-[var(--color-accent)]" bind:checked={isPublic} />
			</label>
		{/if}

		<div>
			<span class="mb-1.5 block text-sm text-muted">{kind === 'dm' ? 'To' : 'Invite people'}</span>
			{#if picked.length}
				<div class="mb-2 flex flex-wrap gap-1.5">
					{#each picked as p (p.userId)}
						<span class="flex items-center gap-1.5 rounded-full bg-raised py-0.5 pr-1 pl-0.5 text-sm">
							<Avatar mxc={p.avatarUrl} name={p.displayName ?? p.userId} id={p.userId} size={20} />
							{p.displayName ?? p.userId}
							<button class="grid size-5 place-items-center rounded-full hover:bg-active" aria-label="Remove" onclick={() => (picked = picked.filter((x) => x.userId !== p.userId))}>
								<span class="icon-[lucide--x] size-3"></span>
							</button>
						</span>
					{/each}
				</div>
			{/if}
			<input class="field" bind:value={query} placeholder="Search by name or @user:server" />
			{#if results.length}
				<ul class="mt-1.5 space-y-px">
					{#each results as u (u.userId)}
						<li>
							<button
								class="row h-10 w-full"
								onclick={() => {
									if (!picked.some((p) => p.userId === u.userId)) picked = [...picked, u];
									query = '';
								}}
							>
								<Avatar mxc={u.avatarUrl} name={u.displayName ?? u.userId} id={u.userId} size={28} />
								<span class="min-w-0 flex-1 text-left">
									<span class="block truncate text-sm text-fg">{u.displayName ?? u.userId}</span>
									{#if u.displayName}<span class="block truncate text-xs text-subtle">{u.userId}</span>{/if}
								</span>
							</button>
						</li>
					{/each}
				</ul>
			{/if}
		</div>

		<button class="btn-primary w-full" disabled={busy || (kind === 'dm' && picked.length === 0)} onclick={create}>
			{#if busy}<span class="icon-[lucide--loader-circle] size-4 animate-spin"></span>{/if}
			{kind === 'dm' ? 'Start conversation' : 'Create room'}
		</button>

		{#if kind === 'room'}
			<div class="flex items-center gap-3 text-xs text-subtle"><span class="h-px flex-1 bg-line"></span>or join one<span class="h-px flex-1 bg-line"></span></div>
			<div class="flex gap-2">
				<input class="field" bind:value={alias} placeholder="#room:server or a link" />
				<button class="btn-soft" disabled={busy || !alias.trim()} onclick={join}>Join</button>
			</div>
		{/if}

		{#if error}<p class="rounded-md bg-danger/10 px-3 py-2 text-sm text-danger">{error}</p>{/if}
	</div>
</Dialog>
