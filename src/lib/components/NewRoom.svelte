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

<Dialog title={kind === 'dm' ? 'New message' : 'New room'} {onclose} width={420}>
	<div class="space-y-4">
		{#if kind === 'room'}
			<label class="block">
				<span class="mb-1.5 block text-[13px] font-medium text-muted">Name</span>
				<!-- svelte-ignore a11y_autofocus -->
				<input class="field" bind:value={name} placeholder="general" autofocus />
			</label>
			<label class="block">
				<span class="mb-1.5 block text-[13px] font-medium text-muted">Topic</span>
				<input class="field" bind:value={topic} />
			</label>
			<label class="flex cursor-pointer items-center justify-between gap-3">
				<span class="text-[13px] font-medium text-muted">Public</span>
				<input type="checkbox" class="peer sr-only" bind:checked={isPublic} />
				<span class="relative h-5 w-9 rounded-full bg-line-strong transition-colors peer-checked:bg-accent peer-focus-visible:ring-2 peer-focus-visible:ring-accent/40 after:absolute after:top-0.5 after:left-0.5 after:size-4 after:rounded-full after:bg-white after:shadow after:transition-transform peer-checked:after:translate-x-4"></span>
			</label>
		{/if}

		<div>
			<span class="mb-1.5 block text-[13px] font-medium text-muted">{kind === 'dm' ? 'To' : 'Invite'}</span>
			<div class="flex min-h-9 flex-wrap items-center gap-1 rounded-lg border border-line-strong bg-main px-1.5 py-1 focus-within:border-accent focus-within:ring-3 focus-within:ring-accent/20">
				{#each picked as p (p.userId)}
					<span class="flex h-6 items-center gap-1.5 rounded-full bg-raised pr-1 pl-0.5 text-[13px]">
						<Avatar mxc={p.avatarUrl} name={p.displayName ?? p.userId} id={p.userId} size={20} />
						{p.displayName ?? p.userId}
						<button class="grid size-4 place-items-center rounded-full text-subtle hover:bg-active hover:text-fg" aria-label="Remove" onclick={() => (picked = picked.filter((x) => x.userId !== p.userId))}>
							<span class="icon-[lucide--x] size-3"></span>
						</button>
					</span>
				{/each}
				<!-- svelte-ignore a11y_autofocus -->
				<input class="h-6 min-w-32 flex-1 bg-transparent px-1.5 text-sm outline-none placeholder:text-subtle" bind:value={query} placeholder={picked.length ? '' : 'Name or @user:server'} autofocus={kind === 'dm'} />
			</div>
			{#if results.length}
				<ul class="mt-1 space-y-px">
					{#each results as u (u.userId)}
						<li>
							<button
								class="flex h-10 w-full items-center gap-2.5 rounded-lg px-2 text-left hover:bg-hover"
								onclick={() => {
									if (!picked.some((p) => p.userId === u.userId)) picked = [...picked, u];
									query = '';
								}}
							>
								<Avatar mxc={u.avatarUrl} name={u.displayName ?? u.userId} id={u.userId} size={26} />
								<span class="min-w-0 flex-1 leading-tight">
									<span class="block truncate text-[13px] font-medium">{u.displayName ?? u.userId}</span>
									{#if u.displayName}<span class="block truncate text-xs text-subtle">{u.userId}</span>{/if}
								</span>
							</button>
						</li>
					{/each}
				</ul>
			{/if}
		</div>

		{#if error}<p class="flex items-start gap-1.5 text-[13px] text-danger"><span class="icon-[lucide--circle-alert] mt-px size-3.5 shrink-0"></span>{error}</p>{/if}

		<button class="btn-primary btn-lg w-full" disabled={busy || (kind === 'dm' && picked.length === 0)} onclick={create}>
			{#if busy}<span class="icon-[lucide--loader-circle] size-4 animate-spin"></span>{/if}
			{kind === 'dm' ? 'Start' : 'Create'}
		</button>

		{#if kind === 'room'}
			<div class="flex gap-2 border-t border-line pt-4">
				<input class="field" bind:value={alias} placeholder="#room:server" />
				<button class="btn-soft h-9" disabled={busy || !alias.trim()} onclick={join}>Join</button>
			</div>
		{/if}
	</div>
</Dialog>
