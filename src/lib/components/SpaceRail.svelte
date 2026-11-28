<script lang="ts">
	import Avatar from './Avatar.svelte';
	import { tip } from '#lib/client/tooltip.ts';
	import { rooms, ui } from '#lib/client/state.svelte.ts';
	import { openMenu } from './Menu.svelte';
	import NewRoom from './NewRoom.svelte';
	import { openExplore } from './Explore.svelte';
	import { leftRooms } from './LeftRooms.svelte';

	/** Opens the current space's menu, when its icon is clicked again. */
	let { onspacemenu }: { onspacemenu?: (e: MouseEvent) => void } = $props();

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
		const after = e.clientX > r.left + r.width / 2;
		const list = rooms.topSpaces.map((s) => s.id);
		drop = { before: after ? list[list.indexOf(id) + 1] : id };
	}

	function end() {
		if (dragging && drop && drop.before !== dragging) rooms.moveSpace(dragging, drop.before);
		dragging = undefined;
		drop = undefined;
	}

	// Keep the current place in view: Chats scrolls the strip back to its start, a space is
	// brought fully into view (with room for its ring) if it's cut off.
	let strip = $state<HTMLElement>();
	// Fade an edge only where there's more to scroll to.
	let more = $state({ left: false, right: false });
	function measure() {
		if (!strip) return;
		more = { left: strip.scrollLeft > 1, right: strip.scrollLeft + strip.clientWidth < strip.scrollWidth - 1 };
	}
	$effect(() => {
		if (!strip) return;
		const ro = new ResizeObserver(measure);
		ro.observe(strip);
		for (const c of strip.children) ro.observe(c);
		return () => ro.disconnect();
	});
	$effect(() => {
		void rooms.topSpaces.length;
		queueMicrotask(measure);
	});
	$effect(() => {
		const place = ui.place;
		if (!strip) return;
		if (place === 'chats') return void strip.scrollTo({ left: 0, behavior: 'smooth' });
		const el = strip.querySelector<HTMLElement>('[aria-current="page"]');
		if (!el) return;
		const s = strip.getBoundingClientRect();
		const r = el.getBoundingClientRect();
		if (r.left < s.left + 32) strip.scrollBy({ left: r.left - s.left - 32, behavior: 'smooth' });
		else if (r.right > s.right - 32) strip.scrollBy({ left: r.right - s.right + 32, behavior: 'smooth' });
	});
</script>

{#snippet marks(mentions: number, unread: boolean)}
	{#if mentions > 0}
		<span class="count">{mentions > 99 ? '99+' : mentions}</span>
	{:else if unread}
		<span class="dot"></span>
	{/if}
{/snippet}

<div class="flex shrink-0 items-center gap-2 pt-[calc(env(safe-area-inset-top)+10px)] pr-[12px]">
	<nav bind:this={strip} class="strip flex min-w-0 flex-1 items-center overflow-x-auto" class:more-left={more.left} class:more-right={more.right} aria-label="Spaces" onscroll={measure}>
		<button
			class="tile grid place-items-center {ui.place === 'chats' ? 'current bg-fg text-main' : 'bg-sunken text-muted hover:text-fg'}"
			use:tip={{ text: 'Chats', side: 'bottom' }}
			aria-label="Chats"
			aria-current={ui.place === 'chats' ? 'page' : undefined}
			onclick={() => ui.go('chats')}
		>
			<span class="icon-[lucide--message-circle] size-[18px]"></span>
			{@render marks(chatsBadge.mentions + invites, false)}
		</button>

		{#if rooms.topSpaces.length}<span class="sep" aria-hidden="true"></span>{/if}

		{#each rooms.topSpaces as space (space.id)}
			{@const active = ui.place === space.id}
			{@const badge = rooms.spaceBadge(space.id)}
			<span
				class="relative flex shrink-0 {dragging === space.id ? 'opacity-40' : ''}"
				draggable="true"
				role="listitem"
				ondragstart={(e) => {
					dragging = space.id;
					e.dataTransfer?.setData('text/plain', space.id);
					if (e.dataTransfer) e.dataTransfer.effectAllowed = 'move';
				}}
				ondragover={(e) => over(e, space.id)}
				ondrop={(e) => (e.preventDefault(), end())}
				ondragend={end}
			>
				{#if dragging && drop?.before === space.id}<span class="drop-mark -left-[6px]"></span>{/if}
				<button
					class="tile {active ? 'current' : ''}"
					use:tip={{ text: space.name, side: 'bottom' }}
					aria-label={space.name}
					aria-current={active ? 'page' : undefined}
					onclick={(e) => (active ? onspacemenu?.(e) : ui.go(space.id))}
				>
					<span class="block overflow-hidden rounded-[11px]"><Avatar mxc={space.avatarUrl} name={space.name} id={space.id} size={36} shape="squircle" class="rounded-none!" /></span>
					{@render marks(badge.mentions, badge.unread)}
				</button>
				{#if dragging && drop && drop.before === undefined && space.id === rooms.topSpaces.at(-1)?.id}<span class="drop-mark -right-[6px]"></span>{/if}
			</span>
		{/each}
	</nav>

	<button
		class="tile grid place-items-center bg-sunken text-muted hover:text-fg"
		use:tip={{ text: 'Add a space', side: 'bottom' }}
		aria-label="Add a space"
		onclick={(e) =>
			openMenu(e, [
				{ label: 'New space', icon: 'icon-[lucide--plus]', action: () => (creating = true) },
				{ label: 'Explore rooms', icon: 'icon-[lucide--compass]', action: () => openExplore() },
				{ label: 'Left rooms', icon: 'icon-[lucide--archive]', action: () => (leftRooms.open = true) }
			])}
	>
		<span class="icon-[lucide--plus] size-[18px]"></span>
	</button>
</div>

{#if creating}<NewRoom kind="space" onclose={() => (creating = false)} />{/if}

<style>
	/* Every tile is the same 36px squircle; the strip leaves room around them for the ring and marks. */
	.strip {
		gap: 12px;
		padding: 6px 8px 6px 12px;
		scrollbar-width: none;
	}
	.strip.more-right {
		mask-image: linear-gradient(to right, #000 calc(100% - 28px), transparent);
	}
	.strip.more-left {
		mask-image: linear-gradient(to left, #000 calc(100% - 28px), transparent);
	}
	.strip.more-left.more-right {
		mask-image: linear-gradient(to right, transparent, #000 28px, #000 calc(100% - 28px), transparent);
	}
	.strip::-webkit-scrollbar {
		display: none;
	}
	.tile {
		position: relative;
		flex: none;
		display: block;
		width: 36px;
		height: 36px;
		border-radius: 11px;
		line-height: 0;
		transition:
			color 120ms,
			box-shadow 120ms,
			transform 120ms;
	}
	.tile.grid {
		display: grid;
	}
	.tile:active {
		transform: scale(0.95);
	}
	/* The current space: a ring set off from the tile. Chats is a solid tile instead, so no ring. */
	.tile.current:not(.grid) {
		box-shadow:
			0 0 0 2px var(--color-sidebar),
			0 0 0 3.5px var(--color-fg);
	}
	.sep {
		flex: none;
		width: 1px;
		height: 20px;
		background: var(--color-line-strong);
	}
	/* A count sits on the corner, inside the gap to the next tile; a dot is unread without a count. */
	.count {
		position: absolute;
		bottom: -3px;
		right: -4px;
		min-width: 15px;
		height: 15px;
		padding: 0 4px;
		border-radius: 8px;
		display: grid;
		place-items: center;
		font-size: 10px;
		font-weight: 650;
		line-height: 1;
		font-variant-numeric: tabular-nums;
		background: var(--color-accent);
		color: var(--color-accent-fg);
		box-shadow: 0 0 0 2px var(--color-sidebar);
	}
	.dot {
		position: absolute;
		bottom: -2px;
		right: -2px;
		width: 8px;
		height: 8px;
		border-radius: 50%;
		background: var(--color-fg);
		box-shadow: 0 0 0 2px var(--color-sidebar);
	}
	.drop-mark {
		position: absolute;
		top: 4px;
		width: 2px;
		height: 28px;
		border-radius: 1px;
		background: var(--color-accent);
	}
</style>
