<script lang="ts">
	import Avatar from './Avatar.svelte';
	import { rooms, ui } from '#lib/client/state.svelte.ts';

	const dmBadge = $derived(rooms.badge(rooms.dms));
	const homeBadge = $derived(rooms.badge(rooms.home));
	const invites = $derived(rooms.invites.length);
</script>

{#snippet pip(badge: { mentions: number; unread: boolean }, active: boolean)}
	<span
		class="absolute top-1/2 -left-3 w-1 -translate-y-1/2 rounded-r-full bg-fg transition-all duration-200 ease-[var(--ease-snap)] {active
			? 'h-9'
			: badge.unread
				? 'h-2'
				: 'h-0'}"
	></span>
	{#if badge.mentions > 0}
		<span class="badge absolute -right-1 -bottom-1 ring-4 ring-rail">{badge.mentions > 99 ? '99+' : badge.mentions}</span>
	{/if}
{/snippet}

<nav class="scroll flex w-[72px] shrink-0 flex-col items-center gap-2 bg-rail py-3" aria-label="Spaces">
	<div class="group relative">
		<button
			class="grid size-12 place-items-center rounded-[30%] transition-all duration-200 {ui.place === 'dms'
				? 'bg-accent text-accent-fg'
				: 'bg-sidebar text-muted hover:bg-accent hover:text-accent-fg'}"
			aria-current={ui.place === 'dms' ? 'page' : undefined}
			title="Direct messages"
			onclick={() => ui.go('dms')}
		>
			<span class="icon-[lucide--message-circle] size-6"></span>
		</button>
		{@render pip(dmBadge, ui.place === 'dms')}
	</div>

	<div class="group relative">
		<button
			class="grid size-12 place-items-center rounded-[30%] transition-all duration-200 {ui.place === 'home'
				? 'bg-accent text-accent-fg'
				: 'bg-sidebar text-muted hover:bg-accent hover:text-accent-fg'}"
			aria-current={ui.place === 'home' ? 'page' : undefined}
			title="Home"
			onclick={() => ui.go('home')}
		>
			<span class="icon-[lucide--house] size-6"></span>
		</button>
		{@render pip({ mentions: homeBadge.mentions + invites, unread: homeBadge.unread }, ui.place === 'home')}
	</div>

	<div class="h-px w-8 bg-line-strong"></div>

	{#each rooms.topSpaces as space (space.id)}
		{@const active = ui.place === space.id}
		<div class="relative">
			<button
				class="block rounded-[30%] transition-transform active:translate-y-px"
				aria-current={active ? 'page' : undefined}
				title={space.name}
				onclick={() => ui.go(space.id)}
			>
				<Avatar mxc={space.avatarUrl} name={space.name} id={space.id} size={48} shape="squircle" class={active ? '' : 'opacity-90 hover:opacity-100'} />
			</button>
			{@render pip(rooms.spaceBadge(space.id), active)}
		</div>
	{/each}
</nav>
