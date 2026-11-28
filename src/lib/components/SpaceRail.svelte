<script lang="ts">
	import Avatar from './Avatar.svelte';
	import { tip } from '#lib/client/tooltip.ts';
	import { rooms, ui } from '#lib/client/state.svelte.ts';

	const dmBadge = $derived(rooms.badge(rooms.dms));
	const homeBadge = $derived(rooms.badge(rooms.home));
	const invites = $derived(rooms.invites.length);
</script>

{#snippet item(label: string, active: boolean, badge: { mentions: number; unread: boolean }, onclick: () => void, tile: import('svelte').Snippet)}
	<div class="group relative flex w-full justify-center">
		<span
			class="absolute top-1/2 left-0 w-[3px] -translate-y-1/2 rounded-r-full bg-fg transition-[height,opacity] duration-200 ease-[var(--ease-snap)] {active
				? 'h-6 opacity-100'
				: badge.unread
					? 'h-1.5 opacity-100 group-hover:h-3'
					: 'h-0 opacity-0 group-hover:h-3 group-hover:opacity-60'}"
		></span>
		<button class="relative rounded-xl transition-transform active:scale-95" use:tip={{ text: label, side: 'right' }} aria-label={label} aria-current={active ? 'page' : undefined} {onclick}>
			{@render tile()}
			{#if badge.mentions > 0}
				<span class="badge absolute -right-1 -bottom-1 ring-[3px] ring-rail">{badge.mentions > 99 ? '99+' : badge.mentions}</span>
			{/if}
		</button>
	</div>
{/snippet}

{#snippet glyph(icon: string, active: boolean)}
	<span class="grid size-10 place-items-center rounded-xl transition-colors {active ? 'bg-accent text-accent-fg' : 'bg-raised text-muted group-hover:text-fg'}">
		<span class="{icon} size-5"></span>
	</span>
{/snippet}

<nav class="scroll flex w-[60px] shrink-0 flex-col items-center gap-2 bg-rail py-2.5" aria-label="Spaces">
	{#snippet dmTile()}{@render glyph('icon-[lucide--message-circle]', ui.place === 'dms')}{/snippet}
	{@render item('Direct messages', ui.place === 'dms', dmBadge, () => ui.go('dms'), dmTile)}

	{#snippet homeTile()}{@render glyph('icon-[lucide--house]', ui.place === 'home')}{/snippet}
	{@render item('Home', ui.place === 'home', { mentions: homeBadge.mentions + invites, unread: homeBadge.unread }, () => ui.go('home'), homeTile)}

	{#if rooms.topSpaces.length}<div class="my-0.5 h-px w-6 shrink-0 bg-line-strong"></div>{/if}

	{#each rooms.topSpaces as space (space.id)}
		{@const active = ui.place === space.id}
		{#snippet spaceTile()}
			<Avatar mxc={space.avatarUrl} name={space.name} id={space.id} size={40} shape="squircle" />
		{/snippet}
		{@render item(space.name, active, rooms.spaceBadge(space.id), () => ui.go(space.id), spaceTile)}
	{/each}
</nav>
