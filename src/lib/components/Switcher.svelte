<script lang="ts">
	import { rooms, ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';

	let {
		onclose,
		onpick,
		placeholder = 'Search',
		only
	}: { onclose: () => void; onpick?: (roomId: string) => void; placeholder?: string; only?: 'joined' } = $props();

	let query = $state('');
	let selected = $state(0);
	let dialog = $state<HTMLDialogElement>();

	$effect(() => dialog?.showModal());

	const results = $derived.by(() => {
		const q = query.toLowerCase().trim();
		const all = only === 'joined' ? rooms.joined : rooms.all;
		const list = q
			? all.filter((r) => r.name.toLowerCase().includes(q) || r.alias?.toLowerCase().includes(q))
					.sort((a, b) => Number(b.name.toLowerCase().startsWith(q)) - Number(a.name.toLowerCase().startsWith(q)))
			: all;
		return list.slice(0, 12);
	});
	$effect(() => {
		void query;
		selected = 0;
	});

	function go(id: string) {
		if (onpick) return onpick(id);
		ui.reveal(id);
		onclose();
	}

	function onkeydown(e: KeyboardEvent) {
		if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
			e.preventDefault();
			selected = (selected + (e.key === 'ArrowDown' ? 1 : results.length - 1)) % Math.max(1, results.length);
		} else if (e.key === 'Enter' && results[selected]) go(results[selected].id);
	}
</script>

<dialog
	bind:this={dialog}
	class="floating animate-pop mx-auto mt-[14vh] w-[calc(100vw-32px)] max-w-[560px] overflow-hidden p-0 text-fg backdrop:bg-black/40"
	oncancel={(e) => (e.preventDefault(), onclose())}
	onclick={(e) => e.target === dialog && onclose()}
>
	<div class="flex items-center gap-2.5 border-b border-line px-4">
		<span class="icon-[lucide--search] size-[18px] text-subtle"></span>
		<!-- svelte-ignore a11y_autofocus -->
		<input class="h-12 flex-1 bg-transparent text-[15px] outline-none placeholder:text-subtle" {placeholder} bind:value={query} {onkeydown} autofocus />
		<kbd class="rounded border border-line px-1.5 font-sans text-[11px] text-subtle">esc</kbd>
	</div>
	<ul class="max-h-[50vh] overflow-y-auto p-1.5">
		{#each results as r, i (r.id)}
			{@const where = r.isDm ? 'Direct message' : (rooms.topSpaces.find((s) => s.descendants.includes(r.id))?.name ?? '')}
			<li>
				<button class="flex h-10 w-full items-center gap-2.5 rounded-lg px-2.5 text-left {i === selected ? 'bg-hover' : ''}" onclick={() => go(r.id)} onpointerenter={() => (selected = i)}>
					{#if r.isDm}
						<Avatar mxc={r.avatarUrl} name={r.name} id={r.heroes[0]?.userId ?? r.id} size={22} />
					{:else}
						<span class="grid size-[22px] place-items-center"><span class="icon-[lucide--hash] size-4 text-subtle"></span></span>
					{/if}
					<span class="min-w-0 flex-1 truncate">{r.name}</span>
					{#if r.unread.mentions > 0}<span class="badge">{r.unread.mentions}</span>{/if}
					<span class="max-w-[40%] truncate text-xs text-subtle">{where}</span>
				</button>
			</li>
		{:else}
			<li class="py-10 text-center text-[13px] text-subtle">No matches</li>
		{/each}
	</ul>
</dialog>
