<script lang="ts">
	import { sdk } from '#lib/client/bridge.ts';
	import { rooms, session, ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import Dialog from './Dialog.svelte';
	import Toggle from './Toggle.svelte';

	// `invite`: people into a room or space that already exists (`roomId`).
	let { kind, roomId, onclose }: { kind: 'room' | 'space' | 'dm' | 'invite'; roomId?: string; onclose: () => void } = $props();
	const people = $derived(kind === 'dm' || kind === 'invite');

	let name = $state('');
	let topic = $state('');
	let isPublic = $state(false);
	let query = $state('');
	let results = $state<{ userId: string; displayName?: string; avatarUrl?: string }[]>([]);
	let picked = $state<{ userId: string; displayName?: string; avatarUrl?: string }[]>([]);
	let busy = $state(false);
	let error = $state<string>();
	let alias = $state('');

	type Person = { userId: string; displayName?: string; avatarUrl?: string };
	// Before you type: the people you talk to most, your direct chats first, most recent first.
	const suggested = $derived.by(() => {
		const me = session.value.userId;
		const seen = new Set<string>([...(me ? [me] : []), ...picked.map((p) => p.userId)]);
		const out: Person[] = [];
		const joined = rooms.order.map((id) => rooms.get(id)).filter((r) => r?.membership === 'joined');
		for (const pass of [true, false])
			for (const r of joined)
				if (!!r!.isDm === pass)
					for (const h of r!.heroes)
						if (!seen.has(h.userId) && out.length < 5) {
							seen.add(h.userId);
							out.push(h);
						}
		return out;
	});
	const shown = $derived(query.trim().length >= 2 ? results : people ? suggested : []);
	function pick(u: Person) {
		if (!picked.some((p) => p.userId === u.userId)) picked = [...picked, u];
		query = '';
		input?.focus();
	}
	let input = $state<HTMLInputElement>();

	/** The term the results are for: until they arrive, no "no one" message. */
	let searched = $state('');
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
			searched = q;
		}, 200);
	});

	async function create() {
		busy = true;
		error = undefined;
		try {
			if (kind === 'invite' && roomId) {
				for (const p of picked) await sdk.invite({ roomId, userId: p.userId });
				return onclose();
			}
			if (kind === 'dm' && picked.length === 1) {
				const existing = await sdk.dmRoom(picked[0].userId);
				if (existing) {
					ui.open(existing, { place: 'chats' });
					return onclose();
				}
			}
			const id = await sdk.createRoom({
				name: kind !== 'dm' ? name.trim() || undefined : undefined,
				topic: topic.trim() || undefined,
				isPublic: kind !== 'dm' && isPublic,
				encrypted: kind === 'dm' || (kind === 'room' && !isPublic),
				invite: picked.map((p) => p.userId),
				isDm: kind === 'dm',
				isSpace: kind === 'space',
				spaceId: ui.place !== 'chats' ? ui.place : undefined
			});
			if (kind === 'space') ui.go(id);
			else ui.open(id);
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

<Dialog title={kind === 'dm' ? 'New message' : kind === 'invite' ? `Invite to ${rooms.get(roomId ?? '')?.name ?? rooms.space(roomId ?? '')?.name ?? 'this space'}` : kind === 'space' ? 'New space' : 'New room'} {onclose} width={420}>
	<div class="space-y-4">
		{#if !people}
			<label class="block">
				<span class="mb-1.5 block px-4 text-[13px] font-semibold text-muted">Name</span>
				<!-- svelte-ignore a11y_autofocus -->
				<input class="field" bind:value={name} placeholder={kind === 'space' ? 'Design Club' : 'reading-group'} autofocus />
			</label>
			<label class="block">
				<span class="mb-1.5 block px-4 text-[13px] font-semibold text-muted">Topic</span>
				<input class="field" bind:value={topic} placeholder="What it’s for" />
			</label>
			<label class="flex cursor-pointer items-center justify-between gap-3">
				<span class="px-4 text-[13px] font-semibold text-muted">Public</span>
				<Toggle checked={isPublic} onchange={(on) => (isPublic = on)} label="Public" />
			</label>
		{/if}

		<div>
			<span class="mb-1.5 block px-4 text-[13px] font-semibold text-muted">{kind === 'dm' ? 'To' : kind === 'invite' ? 'People' : 'Invite'}</span>
			<div class="flex min-h-10 flex-wrap items-center gap-1 rounded-[20px] bg-sunken px-2 py-2 transition-shadow focus-within:ring-2 focus-within:ring-accent">
				{#each picked as p (p.userId)}
					<span class="flex h-6 items-center gap-1.5 rounded-full bg-main pr-1 pl-0.5 text-[13px] shadow-[0_0_0_1px_var(--color-line)]">
						<Avatar mxc={p.avatarUrl} name={p.displayName ?? p.userId} id={p.userId} size={20} />
						{p.displayName ?? p.userId}
						<button class="grid size-4 place-items-center rounded-full text-subtle hover:bg-active hover:text-fg" aria-label="Remove" onclick={() => (picked = picked.filter((x) => x.userId !== p.userId))}>
							<span class="icon-[lucide--x] size-3"></span>
						</button>
					</span>
				{/each}
				<!-- svelte-ignore a11y_autofocus -->
				<input bind:this={input} class="h-6 min-w-32 flex-1 bg-transparent px-2 text-[15px] outline-none placeholder:text-subtle" bind:value={query} placeholder={picked.length ? '' : 'Name or @user:server'} autofocus={people}
					onkeydown={(e) => {
						if (e.key === 'Enter' && query.trim().length >= 2 && results[0]) (e.preventDefault(), pick(results[0]));
						// Everyone's in: Return starts the conversation.
						else if (e.key === 'Enter' && !query.trim() && people && picked.length && !busy) (e.preventDefault(), create());
						else if (e.key === 'Backspace' && !query && picked.length) picked = picked.slice(0, -1);
					}} />
			</div>
			{#if !results.length && searched && searched === query.trim()}
				<p class="animate-fade px-1 pt-2.5 text-[13px] leading-snug text-subtle">No results</p>
			{/if}
			{#if shown.length}
				{#if shown === suggested}<p class="mt-3.5 mb-1 px-1 text-[13px] font-medium text-muted">Suggested</p>{/if}
				<ul class="mt-1 space-y-px">
					{#each shown as u (u.userId)}
						<li>
							<button class="flex h-14 w-full items-center gap-3 rounded-full px-2 text-left transition-colors hover:bg-hover focus-visible:bg-hover" onclick={() => pick(u)}>
								<Avatar mxc={u.avatarUrl} name={u.displayName ?? u.userId} id={u.userId} size={40} />
								<span class="min-w-0 flex-1 leading-tight">
									<span class="block truncate text-[15.5px] font-semibold">{u.displayName ?? u.userId}</span>
									{#if u.displayName}<span class="mt-0.5 block truncate text-[13.5px] text-subtle">{u.userId}</span>{/if}
								</span>
							</button>
						</li>
					{/each}
				</ul>
			{/if}
		</div>

		{#if error}<p class="flex items-start gap-1.5 text-[13px] text-danger"><span class="icon-[lucide--circle-alert] mt-px size-3.5 shrink-0"></span>{error}</p>{/if}

		<button class="btn-primary btn-lg w-full" disabled={busy || (people && picked.length === 0) || (kind === 'space' && !name.trim())} onclick={create}>
			{#if busy}<span class="icon-[lucide--loader-circle] size-4 animate-spin"></span>{/if}
			{kind === 'dm' ? 'Start' : kind === 'invite' ? 'Invite' : 'Create'}
		</button>

		{#if kind === 'room'}
			<div class="border-t border-line pt-4">
				<label for="join-alias" class="mb-1.5 block px-4 text-[13px] font-semibold text-muted">Or join one by its address</label>
				<form class="flex gap-2" onsubmit={(e) => (e.preventDefault(), join())}>
					<input id="join-alias" class="field" bind:value={alias} placeholder="#room:server" spellcheck="false" autocapitalize="off" />
					<button class="btn-soft h-10 px-4" disabled={busy || !alias.trim()}>Join</button>
				</form>
			</div>
		{/if}
	</div>
</Dialog>
