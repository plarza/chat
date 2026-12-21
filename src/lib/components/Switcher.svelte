<script lang="ts" module>
	/** ⌘K: jump to any chat. */
	export const switcher = $state({ open: false });
</script>

<script lang="ts">
	import { trackDialog } from '#lib/client/dialogs.svelte.ts';
	import { dialogOut } from '#lib/client/motion.ts';
	import Empty from './Empty.svelte';
	import { rooms, ui } from '#lib/client/state.svelte.ts';
	import { untrack } from 'svelte';
	import Avatar from './Avatar.svelte';

	let {
		onclose,
		onpick,
		placeholder = 'Search',
		only,
		exclude
	}: { onclose: () => void; onpick?: (roomId: string) => void; placeholder?: string; only?: 'joined'; exclude?: (roomId: string) => boolean } = $props();

	let query = $state('');
	let selected = $state(0);
	let dialog = $state<HTMLDialogElement>();

	$effect(() => dialog?.showModal());

	// Jumping (not picking for something else) drops from the sidebar's search field on a wide
	// screen, so it opens where you'd look; on a phone it's centred.
	const anchor = !untrack(() => onpick) && matchMedia('(min-width: 768px)').matches ? document.querySelector('[data-search]')?.getBoundingClientRect() : undefined;

	const results = $derived.by(() => {
		const q = query.toLowerCase().trim();
		const all = (only === 'joined' ? rooms.joined : rooms.all).filter((r) => !exclude?.(r.id));
		const list = q
			? all.filter((r) => r.name.toLowerCase().includes(q) || r.alias?.toLowerCase().includes(q))
					.sort((a, b) => Number(b.name.toLowerCase().startsWith(q)) - Number(a.name.toLowerCase().startsWith(q)))
			: byRecent(all);
		return list.slice(0, 12);
	});
	$effect(() => {
		void query;
		selected = 0;
	});
	// The highlighted row stays in view as the arrow keys move it.
	let list = $state<HTMLUListElement>();
	$effect(() => {
		list?.children[selected]?.scrollIntoView({ block: 'nearest' });
	});

	/** The rooms you opened last first, without the one you're in (so ⌘K, Enter goes back to the
	 * one before), then the rest by their latest activity. */
	function byRecent<T extends { id: string }>(all: T[]): T[] {
		const rank = new Map(ui.recent.map((id, i) => [id, i]));
		const others = all.filter((r) => r.id !== ui.roomId || !!onpick);
		return others.sort((a, b) => (rank.get(a.id) ?? 1e9) - (rank.get(b.id) ?? 1e9));
	}

	function go(id: string) {
		if (onpick) return onpick(id);
		ui.reveal(id);
		onclose();
	}

	function onkeydown(e: KeyboardEvent) {
		if (e.metaKey || e.ctrlKey || e.altKey) return;
		if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
			e.preventDefault();
			selected = (selected + (e.key === 'ArrowDown' ? 1 : results.length - 1)) % Math.max(1, results.length);
		} else if (e.key === 'Enter' && results[selected]) go(results[selected].id);
	}
</script>

<dialog
	{@attach trackDialog}
	bind:this={dialog}
	out:dialogOut|global={{ sheet: false }}
	class="floating animate-pop overflow-hidden p-0 text-fg {anchor ? 'm-0 w-[440px] origin-top rounded-[26px] backdrop:bg-transparent' : 'mx-auto mt-[14vh] w-[calc(100vw-32px)] max-w-[560px] backdrop:bg-black/40'}"
	style={anchor ? `position:fixed;top:${anchor.top - 6}px;left:${anchor.left - 6}px` : ''}
	oncancel={(e) => (e.preventDefault(), onclose())}
	onclick={(e) => e.target === dialog && onclose()}
>
	<!-- Anchored, its field lies exactly over the sidebar's search field it opened from. -->
	<div class="flex items-center {anchor ? 'm-1.5 h-10 gap-2 rounded-full bg-sunken pr-2 pl-3.5' : 'gap-2.5 border-b border-line px-4'}">
		<span class="icon-[lucide--search] {anchor ? 'size-4' : 'size-[18px]'} shrink-0 text-subtle"></span>
		<!-- svelte-ignore a11y_autofocus -->
		<input class="{anchor ? 'h-10 text-[14.5px]' : 'h-12 text-[15px]'} min-w-0 flex-1 bg-transparent outline-none placeholder:text-subtle" {placeholder} bind:value={query} {onkeydown} autofocus />
		<kbd class="rounded-full border border-line px-2 font-sans text-[11px] text-subtle">esc</kbd>
	</div>
	<ul bind:this={list} class="max-h-[50vh] scroll-py-1.5 overflow-y-auto p-1.5 {anchor ? 'pt-0' : ''}">
		{#each results as r, i (r.id)}
			{const where = $derived(r.isDm ? 'Direct message' : (rooms.topSpaces.find((s) => s.descendants.includes(r.id))?.name ?? ''))}
			<li>
				<button class="flex h-11 w-full items-center gap-2.5 rounded-full px-2.5 text-left {i === selected ? 'bg-active' : ''}" onclick={() => go(r.id)} onpointerenter={() => (selected = i)}>
					<Avatar mxc={r.avatarUrl} name={r.name} id={r.isDm ? (r.heroes[0]?.userId ?? r.id) : r.id} size={26} />
					<span class="min-w-0 flex-1 truncate">{r.name}</span>
					{#if r.unread.mentions > 0}<span class="badge">@{r.unread.mentions}</span>{:else if r.isDm && r.unread.notifications > 0}<span class="badge">{r.unread.notifications}</span>{/if}
					<span class="w-28 shrink-0 truncate text-right text-xs text-subtle">{where}</span>
				</button>
			</li>
		{:else}
			<li><Empty icon="icon-[lucide--search-x]" title="No results" /></li>
		{/each}
	</ul>
</dialog>
