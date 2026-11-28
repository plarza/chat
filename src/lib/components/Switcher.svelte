<script lang="ts">
	import { rooms, ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';

	let { onclose }: { onclose: () => void } = $props();

	let query = $state('');
	let selected = $state(0);
	let dialog = $state<HTMLDialogElement>();

	$effect(() => dialog?.showModal());

	const results = $derived.by(() => {
		const q = query.toLowerCase().trim();
		const list = q
			? rooms.all.filter((r) => r.name.toLowerCase().includes(q) || r.alias?.toLowerCase().includes(q))
					.sort((a, b) => Number(b.name.toLowerCase().startsWith(q)) - Number(a.name.toLowerCase().startsWith(q)))
			: rooms.all;
		return list.slice(0, 12);
	});
	$effect(() => {
		void query;
		selected = 0;
	});

	function go(id: string) {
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
	class="floating animate-pop mx-auto mt-[12vh] w-[calc(100vw-32px)] max-w-[540px] p-0 text-fg backdrop:bg-black/50"
	oncancel={(e) => (e.preventDefault(), onclose())}
	onclick={(e) => e.target === dialog && onclose()}
>
	<div class="flex items-center gap-2 border-b border-line px-4">
		<span class="icon-[lucide--search] size-5 text-subtle"></span>
		<!-- svelte-ignore a11y_autofocus -->
		<input class="h-14 flex-1 bg-transparent text-lg outline-none placeholder:text-subtle" placeholder="Where would you like to go?" bind:value={query} {onkeydown} autofocus />
	</div>
	<ul class="max-h-[50vh] overflow-y-auto p-2">
		{#each results as r, i (r.id)}
			<li>
				<button class="row h-11 w-full {i === selected ? 'bg-active text-fg' : ''}" onclick={() => go(r.id)} onpointerenter={() => (selected = i)}>
					{#if r.isDm}
						<Avatar mxc={r.avatarUrl} name={r.name} id={r.heroes[0]?.userId ?? r.id} size={26} />
					{:else}
						<span class="icon-[lucide--hash] size-5 text-subtle"></span>
					{/if}
					<span class="flex-1 truncate text-left text-fg">{r.name}</span>
					{#if r.unread.mentions > 0}<span class="badge">{r.unread.mentions}</span>{/if}
				</button>
			</li>
		{:else}
			<li class="py-8 text-center text-sm text-subtle">No matches</li>
		{/each}
	</ul>
</dialog>
