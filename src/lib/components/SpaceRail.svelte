<script lang="ts">
	import Avatar from './Avatar.svelte';
	import { tip } from '#lib/client/tooltip.ts';
	import { rooms, ui } from '#lib/client/state.svelte.ts';
	import { openMenu } from './Menu.svelte';
	import NewRoom from './NewRoom.svelte';
	import { openExplore } from './Explore.svelte';
	import { leftRooms } from './LeftRooms.svelte';

	let creating = $state(false);

	const chatsBadge = $derived(rooms.badge(rooms.joined));
	const invites = $derived(rooms.invites.length);

	// Drag to reorder spaces. `drop` is the space the dragged one lands before (undefined: last).
	let dragging = $state<string>();
	let drop = $state<{ before: string | undefined } | undefined>();

	function over(e: DragEvent, id: string) {
		if (!dragging) return;
		e.preventDefault();
		const r = (e.currentTarget as HTMLElement).getBoundingClientRect();
		const after = e.clientY > r.top + r.height / 2;
		const list = rooms.topSpaces.map((s) => s.id);
		const before = after ? list[list.indexOf(id) + 1] : id;
		drop = { before };
	}

	function end() {
		if (dragging && drop && drop.before !== dragging) rooms.moveSpace(dragging, drop.before);
		dragging = undefined;
		drop = undefined;
	}
</script>

{#snippet pip(active: boolean, unread: boolean)}
	<span
		class="absolute top-1/2 left-0 w-1 -translate-y-1/2 rounded-r-full bg-fg transition-[height,opacity] duration-200 ease-[var(--ease-snap)] {active
			? 'h-8 opacity-100'
			: unread
				? 'h-2 opacity-100 group-hover:h-4'
				: 'h-0 opacity-0 group-hover:h-4 group-hover:opacity-60'}"
	></span>
{/snippet}

{#snippet mentions(n: number)}
	{#if n > 0}
		<span class="badge absolute -right-1 -bottom-1 ring-[3px] ring-rail">{n > 99 ? '99+' : n}</span>
	{/if}
{/snippet}

<nav class="scroll flex w-[72px] shrink-0 flex-col items-center gap-2 bg-rail pt-[calc(env(safe-area-inset-top)+0.75rem)] pb-[calc(env(safe-area-inset-bottom)+0.75rem)]" aria-label="Spaces">
	<div class="group relative flex w-full justify-center">
		{@render pip(ui.place === 'chats', chatsBadge.unread)}
		<button
			class="relative grid size-12 place-items-center rounded-2xl transition-colors {ui.place === 'chats' ? 'bg-accent text-accent-fg' : 'bg-raised text-muted hover:text-fg'}"
			use:tip={{ text: 'Chats', side: 'right' }}
			aria-label="Chats"
			aria-current={ui.place === 'chats' ? 'page' : undefined}
			onclick={() => ui.go('chats')}
		>
			<span class="icon-[lucide--message-circle] size-6"></span>
			{@render mentions(chatsBadge.mentions + invites)}
		</button>
	</div>

	{#if rooms.topSpaces.length}<div class="my-0.5 h-0.5 w-8 shrink-0 rounded-full bg-line-strong"></div>{/if}

	<ul class="flex w-full flex-col items-center gap-2">
		{#each rooms.topSpaces as space (space.id)}
			{@const active = ui.place === space.id}
			{@const badge = rooms.spaceBadge(space.id)}
			<li
				class="group relative flex w-full justify-center {dragging === space.id ? 'opacity-40' : ''}"
				draggable="true"
				ondragstart={(e) => {
					dragging = space.id;
					e.dataTransfer?.setData('text/plain', space.id);
					if (e.dataTransfer) e.dataTransfer.effectAllowed = 'move';
				}}
				ondragover={(e) => over(e, space.id)}
				ondrop={(e) => (e.preventDefault(), end())}
				ondragend={end}
			>
				{#if dragging && drop?.before === space.id}<span class="absolute -top-[5px] h-0.5 w-10 rounded-full bg-accent"></span>{/if}
				{@render pip(active, badge.unread)}
				<button
					class="relative rounded-2xl transition-transform active:scale-95"
					use:tip={{ text: space.name, side: 'right' }}
					aria-label={space.name}
					aria-current={active ? 'page' : undefined}
					onclick={() => ui.go(space.id)}
				>
					<Avatar mxc={space.avatarUrl} name={space.name} id={space.id} size={48} shape="squircle" />
					{@render mentions(badge.mentions)}
				</button>
				{#if dragging && drop && drop.before === undefined && space.id === rooms.topSpaces.at(-1)?.id}<span class="absolute -bottom-[5px] h-0.5 w-10 rounded-full bg-accent"></span>{/if}
			</li>
		{/each}
	</ul>

	<button
		class="grid size-12 shrink-0 place-items-center rounded-2xl bg-raised text-muted transition-colors hover:bg-accent hover:text-accent-fg"
		use:tip={{ text: 'Add a space', side: 'right' }}
		aria-label="Add a space"
		onclick={(e) =>
			openMenu(e, [
				{ label: 'New space', icon: 'icon-[lucide--plus]', action: () => (creating = true) },
				{ label: 'Explore rooms', icon: 'icon-[lucide--compass]', action: () => openExplore() },
				{ label: 'Left rooms', icon: 'icon-[lucide--archive]', action: () => (leftRooms.open = true) }
			])}
	>
		<span class="icon-[lucide--plus] size-6"></span>
	</button>
</nav>

{#if creating}<NewRoom kind="space" onclose={() => (creating = false)} />{/if}
