<script lang="ts" module>
	/** ⌘K: jump to any chat. */
	export const switcher = $state({ open: false });
</script>

<script lang="ts">
	import { CommandBar, type Command } from '#ui';
	import { rooms, ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';

	let {
		onclose,
		onpick,
		placeholder = 'Search',
		only,
		exclude
	}: { onclose: () => void; onpick?: (roomId: string) => void; placeholder?: string; only?: 'joined'; exclude?: (roomId: string) => boolean } = $props();

	function find(typed: string): Command[] {
		const q = typed.toLowerCase().trim();
		const all = (only === 'joined' ? rooms.joined : rooms.all).filter((r) => !exclude?.(r.id));
		const list = q
			? all
					.filter((r) => r.name.toLowerCase().includes(q) || r.alias?.toLowerCase().includes(q))
					.sort((a, b) => Number(b.name.toLowerCase().startsWith(q)) - Number(a.name.toLowerCase().startsWith(q)))
			: byRecent(all);
		return list.slice(0, 12).map((r) => ({
			id: r.id,
			name: r.name,
			hint: r.isDm ? 'Direct message' : rooms.topSpaces.find((s) => s.descendants.includes(r.id))?.name,
			run: () => (onpick ?? ui.reveal.bind(ui))(r.id)
		}));
	}

	/** The rooms you opened last first, without the one you're in (so ⌘K, Enter goes back to the
	 * one before), then the rest by their latest activity. */
	function byRecent<T extends { id: string }>(all: T[]): T[] {
		const rank = new Map(ui.recent.map((id, i) => [id, i]));
		const others = all.filter((r) => r.id !== ui.roomId || !!onpick);
		return others.sort((a, b) => (rank.get(a.id) ?? 1e9) - (rank.get(b.id) ?? 1e9));
	}
</script>

<!-- What was picked runs before whoever opened this lets go of what it's for. Jumping (not picking
     for something else) opens over the sidebar's search field, where you'd look. -->
<CommandBar items={find} {placeholder} width={onpick ? 560 : 440} over={onpick ? undefined : (document.querySelector<HTMLElement>('[data-search]') ?? undefined)} onclose={() => queueMicrotask(onclose)}>
	{#snippet row(command)}
		{const r = $derived(rooms.get(command.id!))}
		{#if r}
			<Avatar mxc={r.avatarUrl} name={r.name} id={r.isDm ? (r.heroes[0]?.userId ?? r.id) : r.id} size={26} />
			<span class="name">{r.name}</span>
			{#if r.unread.mentions > 0}<span class="badge">@ {r.unread.mentions}</span>{:else if r.isDm && r.unread.notifications > 0}<span class="badge">{r.unread.notifications}</span>{/if}
		{/if}
	{/snippet}
</CommandBar>
