<script lang="ts">
	import { tip } from '#ui';
	import Avatar from './Avatar.svelte';
	import { rooms, session, ui } from '#lib/client/state.svelte.ts';
	import AccountButton from './AccountButton.svelte';

	// Spaces only: a space opens with a click and closes with another, back to every chat. Its
	// menu is a right-click, or holding it on a phone.
	let { onspacemenu }: { onspacemenu?: (e: MouseEvent, spaceId: string) => void } = $props();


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

{#snippet marks(mentions: number, chats: number)}
	{const n = $derived(mentions || chats)}
	{#if n}<span class={['count', { quiet: !mentions }]}>{n > 99 ? '99+' : n}</span>{/if}
{/snippet}

<div class="flex shrink-0 items-start gap-2 pt-[calc(env(safe-area-inset-top)+4px)] pr-[12px]">
	<nav bind:this={strip} class={['strip flex min-w-0 flex-1 items-start overflow-x-auto', { 'more-left': more.left, 'more-right': more.right }]} aria-label="Spaces" onscroll={measure}>
		<button class={['named', { on: ui.place === 'chats' }]} aria-label="All chats" aria-current={ui.place === 'chats' ? 'page' : undefined} onclick={() => ui.go('chats')}>
			<span class="tile all"><span class="icon-[lucide--messages-square] size-[18px]"></span></span>
			<span class="name">All</span>
		</button>
		{#each rooms.topSpaces as space (space.id)}
			{const active = $derived(ui.place === space.id)}
			{const badge = $derived(rooms.spaceBadge(space.id))}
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
				{#if dragging && drop?.before === space.id}<span class="drop-mark -left-[5px]"></span>{/if}
				<button
					class={['named', { on: active }]}
					{@attach tip(active ? `${space.name} · again for all chats` : space.name, 'bottom')}
					aria-label={space.name}
					aria-current={active ? 'page' : undefined}
					onclick={() => ui.go(active ? 'chats' : space.id)}
					oncontextmenu={(e) => (e.preventDefault(), onspacemenu?.(e, space.id))}
				>
					<span class={['tile', { current: active }]}>
						<Avatar mxc={space.avatarUrl} name={space.name} id={space.id} size={40} shape="squircle" />
						{@render marks(badge.mentions, badge.unread)}
					</span>
					<span class="name">{space.name}</span>
				</button>
				{#if dragging && drop && drop.before === undefined && space.id === rooms.topSpaces.at(-1)?.id}<span class="drop-mark -right-[5px]"></span>{/if}
			</span>
		{/each}
	</nav>

	<div class="relative mt-1.5 ml-0.5 shrink-0">
		<AccountButton size={40} />
		<!-- Offline is said too, in line with the spaces' names. -->
		{#if session.value.sync === 'offline'}<span class="absolute top-full left-1/2 mt-1.5 -translate-x-1/2 text-[11px] leading-[14px] font-medium text-danger" role="status">Offline</span>{/if}
	</div>
</div>


<style>
	/* Every tile is the same 40px rounded square; the strip leaves room around them for the ring and marks. */
	.strip {
		gap: 2px;
		padding: 6px 8px 6px 8px;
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
		width: 40px;
		height: 40px;
		/* Spaces are rounded squares, as everywhere else in the app: people and chats are circles. */
		border-radius: 12px;
		line-height: 0;
		transition:
			color 120ms,
			box-shadow 120ms,
			transform 120ms;
	}
	/* A tile and its name under it. */
	.named {
		display: flex;
		flex: none;
		flex-direction: column;
		align-items: center;
		gap: 6px;
		width: 58px;
	}
	.name {
		max-width: 100%;
		overflow: hidden;
		text-overflow: ellipsis;
		white-space: nowrap;
		font-size: 11px;
		font-weight: 500;
		line-height: 14px;
		color: var(--color-muted);
	}
	.named.on .name {
		font-weight: 700;
		color: var(--color-fg);
	}
	.tile.all {
		display: grid;
		place-items: center;
		background: var(--color-sunken);
		color: var(--color-muted);
	}
	.named.on .tile.all {
		background: var(--color-fg);
		color: var(--color-main);
	}
	.named:active .tile {
		transform: scale(0.95);
	}
	/* The open space: a ring set off from the tile. */
	.tile.current {
		box-shadow:
			0 0 0 2.5px var(--color-sidebar),
			0 0 0 4.5px var(--color-fg);
	}
	/* A count sits on the corner, inside the gap to the next tile; a dot is unread without a count. */
	.count {
		position: absolute;
		top: -4px;
		right: -5px;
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
	.count.quiet {
		background: var(--color-raised);
		color: var(--color-fg);
	}
	.drop-mark {
		position: absolute;
		top: 5px;
		width: 2px;
		height: 30px;
		border-radius: 1px;
		background: var(--color-accent);
	}
</style>
