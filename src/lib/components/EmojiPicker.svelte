<script lang="ts" module>
	import type { Emote } from '#lib/client/emotes.svelte.ts';
	import type { Gif } from '#lib/client/gifs.ts';

	declare const __CHAT_FIRST_EMOJI__: [string, string, string[]][];

	interface Open {
		x: number;
		y: number;
		/** Unicode emoji, or a custom one (then `emoji` is its mxc:// URL). */
		onpick: (emoji: string, custom?: Emote) => void;
		/** Offer this room's custom emoji too. */
		roomId?: string;
		/** Where stickers can be sent: shows their tab. */
		onsticker?: (sticker: Emote) => void;
		/** Where GIFs can be sent: shows their tab. */
		ongif?: (gif: Gif) => void;
	}
	export const picker = $state<{ open?: Open }>({});

	/** Open the picker anchored to an element. */
	export function pickEmoji(anchor: HTMLElement, onpick: (emoji: string, custom?: Emote) => void, opts: Pick<Open, 'roomId' | 'onsticker' | 'ongif'> = {}) {
		const r = anchor.getBoundingClientRect();
		picker.open = { x: r.right, y: r.top, onpick, ...opts };
	}
</script>

<script lang="ts">
	import { fromAction } from 'svelte/attachments';
	import { sheetOrVanish, vanish } from '#lib/client/motion.ts';
	import { canDisplay, GROUPS, loadEmoji, recentEmoji, searchEmoji, useEmoji, type Emoji } from '#lib/client/emoji.ts';
	import { emotes } from '#lib/client/emotes.svelte.ts';
	import MxcImage from './MxcImage.svelte';
	import GifPanel from './GifPanel.svelte';
	import { haptic, narrow, touch } from '#lib/client/device.ts';

	// Eight 40px cells a row inside a 16px margin; tall enough for six rows under the search and
	// the sections.
	const COLS = 8;
	const BLOCK_SIZE = COLS * 4;
	const firstPage: Emoji[] = __CHAT_FIRST_EMOJI__.map(([unicode, label, shortcodes]) =>
		({ unicode, label, shortcodes, group: 0, tags: [] }));
	// A fixed-height block can be skipped without shifting later sections. Only
	// probe glyph support and mount buttons for sections close to the viewport.
	class Section {
		near = $state(false);
	}
	const blocks = new Map<Element, Section>();
	let observer: IntersectionObserver | undefined;
	function observe(node: HTMLElement, block: Section) {
		blocks.set(node, block);
		observer?.observe(node);
		return { destroy() {
			blocks.delete(node);
			observer?.unobserve(node);
		} };
	}
	$effect(() => {
		if (!grid) return;
		const io = new IntersectionObserver((entries) => {
			for (const e of entries) {
				const block = blocks.get(e.target);
				if (block && !e.target.matches(':focus-within')) block.near = e.isIntersecting;
			}
		}, { root: grid, rootMargin: '80px 0px' });
		observer = io;
		for (const node of blocks.keys()) io.observe(node);
		return () => {
			io.disconnect();
			observer = undefined;
		};
	});
	const W = 352;
	const H = 432;

	let all = $state.raw<Emoji[]>([]);
	let query = $state('');
	let hovered = $state<{ glyph?: string; url?: string; name: string; code?: string }>();
	let grid = $state<HTMLDivElement>();
	/** The section scrolled to: its button is the filled one. */
	let current = $state<string>();

	$effect(() => {
		if (picker.open && !all.length) loadEmoji().then((d) => (all = d));
	});

	// A category can have hundreds of entries. Split it into four-row blocks so
	// jumping to Flags never makes us shape all the People glyphs along the way.
	const catalogue = $derived(all.length ? all : firstPage);
	const byGroup = $derived(GROUPS.map((g) => {
		const items = catalogue.filter((e) => e.group === g.id);
		const blocks: Emoji[][] = [];
		for (let i = 0; i < items.length; i += BLOCK_SIZE) blocks.push(items.slice(i, i + BLOCK_SIZE));
		return { ...g, blocks };
	}));
	let tab = $state<'emoji' | 'stickers' | 'gifs'>('emoji');
	const stickerMode = $derived(tab === 'stickers' && !!picker.open?.onsticker);
	const gifMode = $derived(tab === 'gifs' && !!picker.open?.ongif);
	/** Discord's order. */
	const tabs = $derived(([['gifs', 'GIFs'], ['stickers', 'Stickers'], ['emoji', 'Emoji']] as const).filter(([id]) =>
		id === 'emoji' || (id === 'gifs' ? !!picker.open?.ongif : !!picker.open?.onsticker)));
	let gifTrending = $state(false);
	let firstGif = $state<Gif>();
	let hoveredGif = $state<Gif>();
	$effect(() => {
		// A new search starts at the top.
		void query;
		void gifTrending;
		if (gifMode) {
			hoveredGif = undefined;
			grid?.scrollTo({ top: 0 });
		}
	});
	const packs = $derived(picker.open ? emotes.byPack(picker.open.roomId, stickerMode ? 'sticker' : 'emoticon') : []);
	const customResults = $derived.by(() => {
		const q = query.toLowerCase().trim();
		if (!q) return [];
		return packs.flatMap((p) => p.images).filter((e) => e.shortcode.toLowerCase().includes(q) || e.body?.toLowerCase().includes(q));
	});
	const results = $derived(query ? searchEmoji(all, query, 120) : []);
	const recent = $derived(picker.open ? recentEmoji() : []);
	const byUnicode = $derived(new Map(catalogue.map((e) => [e.unicode, e])));

	/** Sections, in order: recent, the room's and your packs, then the standard groups. */
	const sections = $derived([
		...(recent.length && !stickerMode ? [{ id: 'recent', name: 'Recent', icon: 'icon-[lucide--clock]' }] : []),
		...packs.map((p) => ({ id: `pack:${p.pack.id}`, name: p.pack.name, icon: '', pack: p })),
		...(stickerMode ? [] : GROUPS.map((g) => ({ id: `g:${g.id}`, name: g.name, icon: g.icon })))
	]);

	const pos = $derived.by(() => {
		const o = picker.open;
		if (!o) return { x: 0, y: 0 };
		return { x: Math.max(8, Math.min(o.x - W, innerWidth - W - 8)), y: Math.max(8, Math.min(o.y - H - 8, innerHeight - H - 8)) };
	});

	function pick(e: string) {
		useEmoji(e);
		picker.open?.onpick(e);
		close();
	}
	function pickGif(g: Gif) {
		picker.open?.ongif?.(g);
		close();
	}
	function pickCustom(e: Emote) {
		if (stickerMode) picker.open?.onsticker?.(e);
		else picker.open?.onpick(e.url, e);
		close();
	}
	function close() {
		picker.open = undefined;
		query = '';
		hovered = undefined;
		current = undefined;
		requested = undefined;
		tab = 'emoji';
		gifTrending = false;
		hoveredGif = undefined;
	}
	function showTab(t: typeof tab) {
		if (t === tab) return;
		haptic();
		tab = t;
		query = '';
		hovered = undefined;
		hoveredGif = undefined;
		gifTrending = false;
		grid?.scrollTo({ top: 0 });
	}
	let requested = $state<string>();
	$effect(() => {
		if (all.length && requested && grid) {
			const id = requested;
			requested = undefined;
			jump(id);
		}
	});
	/** Where a section begins. Its heading sticks, and then says where it sticks: what's under it doesn't. */
	const startOf = (h: HTMLElement) => ((h.nextElementSibling as HTMLElement | null)?.offsetTop ?? h.offsetTop + h.offsetHeight) - h.offsetHeight;
	function jump(id: string) {
		requested = !all.length && id.startsWith('g:') ? id : undefined;
		const el = grid?.querySelector<HTMLElement>(`[data-section="${CSS.escape(id)}"]`);
		// The grid is the sections' offset parent: offsetTop is already within it.
		if (el && grid) grid.scrollTo({ top: startOf(el) });
		current = id;
	}
	// Which section the top of the grid is in.
	let frame = 0;
	function spy() {
		if (frame) return;
		frame = requestAnimationFrame(() => {
			frame = 0;
			if (!grid) return;
			const top = grid.scrollTop + 4;
			let id: string | undefined = sections[0]?.id;
			for (const h of grid.querySelectorAll<HTMLElement>('[data-section]')) {
				if (startOf(h) <= top) id = h.dataset.section;
				else break;
			}
			current = id;
		});
	}
	$effect(() => {
		if (picker.open && !query && sections.length) queueMicrotask(spy);
	});

	// With many packs the section buttons scroll: the edge fades where there are more, and the
	// section you're in comes into view.
	let nav = $state<HTMLElement>();
	let overflowing = $state(false);
	function measureNav() {
		if (nav) overflowing = nav.scrollLeft + nav.clientWidth < nav.scrollWidth - 1;
	}
	$effect(() => {
		void sections.length;
		queueMicrotask(measureNav);
	});
	$effect(() => {
		const id = current;
		if (id && nav) nav.querySelector<HTMLElement>(`[data-id="${CSS.escape(id)}"]`)?.scrollIntoView({ inline: 'nearest', block: 'nearest' });
	});

	const name = (label: string) => label.charAt(0).toUpperCase() + label.slice(1);
	const show = (e: Emoji) => (hovered = { glyph: e.unicode, name: name(e.label), code: e.shortcodes[0] });
</script>

{#snippet cell(e: Emoji)}
	<button class="cell text-[26px]" aria-label={e.label} onclick={() => pick(e.unicode)} onpointerenter={() => show(e)} onfocus={() => show(e)}>{e.unicode}</button>
{/snippet}
{#snippet custom(e: Emote)}
	<button
		class="cell {stickerMode ? 'sticker' : ''}"
		aria-label=":{e.shortcode}:"
		onclick={() => pickCustom(e)}
		onpointerenter={() => (hovered = { url: e.url, name: e.body || e.shortcode, code: e.shortcode })}
	>
		<MxcImage mxc={e.url} size={stickerMode ? 96 : 32} alt=":{e.shortcode}:" class={stickerMode ? 'size-[68px] object-contain' : 'size-7 object-contain'} />
	</button>
{/snippet}
{#snippet heading(id: string, text: string)}
	<p class="heading" data-section={id}>{text}</p>
{/snippet}

{#if picker.open}
	<!-- svelte-ignore a11y_no_static_element_interactions -->
	<div out:vanish={{ scale: 1, duration: 200 }} class="fixed inset-0 z-50 {narrow() ? 'animate-backdrop bg-black/30' : ''}" onpointerdown={close}></div>
	{const sheet = $derived(narrow())}
	<div
		out:sheetOrVanish={sheet}
		class="picker fixed z-50 flex flex-col overflow-hidden bg-main {sheet ? 'animate-sheet inset-x-0 rounded-t-[26px] pb-[env(safe-area-inset-bottom)]' : 'animate-pop rounded-[26px]'}"
		style={sheet ? 'bottom:var(--keyboard,0px);height:min(460px,62dvh)' : `left:${pos.x}px;top:${pos.y}px;width:${W}px;height:${H}px`}
		role="dialog"
		aria-label="Emoji"
	>
		{#if sheet}<div class="mx-auto mt-2 h-[5px] w-9 shrink-0 rounded-full bg-line-strong" aria-hidden="true"></div>{/if}
		{#if tabs.length > 1}
			<div class="flex shrink-0 gap-1 px-3 {sheet ? 'pt-2.5' : 'pt-3'}" role="tablist">
				{#each tabs as [id, label] (id)}
					<button class="tab {tab === id ? 'on' : ''}" role="tab" aria-selected={tab === id} onclick={() => showTab(id)}>{label}</button>
				{/each}
			</div>
		{/if}
		<div class="shrink-0 px-3 {sheet || tabs.length > 1 ? 'pt-2.5' : 'pt-3'}">
			<label class="flex h-10 items-center gap-2 rounded-full bg-sunken pr-2 text-subtle focus-within:text-fg {gifMode && gifTrending && !query ? 'pl-1' : 'pl-3.5'}">
				{#if gifMode && gifTrending && !query}
					<button class="grid size-8 shrink-0 place-items-center rounded-full hover:bg-active hover:text-fg" aria-label="Back" onclick={() => (gifTrending = false)}><span class="icon-[lucide--arrow-left] size-4"></span></button>
				{:else}
					<span class="icon-[lucide--search] size-4 shrink-0"></span>
				{/if}
				<!-- svelte-ignore a11y_autofocus -->
				<input
					class="h-full min-w-0 flex-1 bg-transparent text-[14.5px] text-fg outline-none placeholder:text-subtle"
					placeholder={gifMode ? (gifTrending ? 'Trending GIFs' : 'Search GIFs') : stickerMode ? 'Search stickers' : 'Search emoji'}
					bind:value={query}
					autofocus={!touch}
					onkeydown={(e) => {
						if (e.isComposing) return;
						if (e.key === 'Escape') close();
						if (e.key === 'Enter') {
							if (gifMode) {
								if (firstGif) pickGif(firstGif);
							} else if (customResults[0]) pickCustom(customResults[0]);
							else if (results[0] && !stickerMode) pick(results[0].unicode);
						}
					}}
				/>
				{#if query}
					<button class="grid size-7 place-items-center rounded-full text-subtle hover:bg-active hover:text-fg" aria-label="Clear" onclick={() => (query = '')}><span class="icon-[lucide--x] size-4"></span></button>
				{/if}
			</label>
		</div>

		{#if !query && sections.length && !gifMode}
			<nav class={['sections flex shrink-0 items-center justify-between gap-0.5 overflow-x-auto px-3 pt-2 pb-1', { 'more': overflowing }]} aria-label="Sections" bind:this={nav} onscroll={measureNav}>
				{#each sections as sec (sec.id)}
					<button class="section {current === sec.id ? 'on' : ''}" data-id={sec.id} aria-label={sec.name} title={sec.name} onclick={() => jump(sec.id)}>
						{#if 'pack' in sec && sec.pack}
							<MxcImage mxc={sec.pack.images[0].url} size={32} alt={sec.name} class="size-5 object-contain" />
						{:else}
							<span class="{sec.icon} size-[17px]"></span>
						{/if}
					</button>
				{/each}
			</nav>
		{/if}

		<!-- svelte-ignore a11y_no_static_element_interactions -->
		<div bind:this={grid} class="scroll relative min-h-0 flex-1 px-4 pb-2" onscroll={spy} onpointerleave={() => ((hovered = undefined), (hoveredGif = undefined))}>
			{#if gifMode}
				<GifPanel bind:query bind:showTrending={gifTrending} bind:first={firstGif} onpick={pickGif} onhover={(g) => (hoveredGif = g)} />
			{:else if stickerMode && !packs.length}
				<p class="px-6 py-16 text-center text-sm text-subtle">No stickers yet</p>
			{:else if query}
				{#if customResults.length}
					<div class="cells pt-2 {stickerMode ? 'stickers' : ''}">
						{#each customResults as e (e.pack + e.shortcode)}{@render custom(e)}{/each}
					</div>
				{/if}
				{#if !stickerMode && results.length}
					<div class="cells pt-2">
						{#each results as e (e.unicode)}{@render cell(e)}{/each}
					</div>
				{/if}
				{#if !customResults.length && (stickerMode || (all.length && !results.length))}
					<p class="py-14 text-center text-[14px] text-subtle">No {stickerMode ? 'stickers' : 'emoji'} for “{query}”</p>
				{/if}
			{:else}
				{#if recent.length && !stickerMode}
					{@render heading('recent', 'Recent')}
					<div class="cells">
						{#each recent as u (u)}
							{const e = $derived(byUnicode.get(u))}
							{#if e}{@render cell(e)}{:else}<button class="cell text-[26px]" onclick={() => pick(u)}>{u}</button>{/if}
						{/each}
					</div>
				{/if}
				{#each packs as p (p.pack.id)}
					{@render heading(`pack:${p.pack.id}`, p.pack.name)}
					<div class="cells {stickerMode ? 'stickers' : ''}">
						{#each p.images as e (e.shortcode)}{@render custom(e)}{/each}
					</div>
				{/each}
				{#if !stickerMode}
					{#each byGroup as g (g.id)}
						{@render heading(`g:${g.id}`, g.name)}
						{#each g.blocks as entries, index (index)}
							{const block = $derived(new Section())}
							{const visible = $derived(block.near || (index < 3 && (current === `g:${g.id}` || (!current && !packs.length && g.id === 0))))}
							<div class="cells" {@attach fromAction(observe, () => (block))} style:height={visible ? undefined : `${Math.ceil(entries.length / COLS) * 40}px`}>
								{#if visible}
									{#each entries as e (e.unicode)}{#if canDisplay(e)}{@render cell(e)}{/if}{/each}
								{/if}
							</div>
						{/each}
					{/each}
				{/if}
			{/if}
		</div>

		<!-- What's under the pointer: big, with its shortcode. A finger has no "under", so
		     the sheet on a phone leaves it out and gives the grid the room. -->
		{#if !sheet}
		<div class="flex h-12 shrink-0 items-center gap-2.5 px-4">
			{#if gifMode}
				<span class="min-w-0 truncate text-[14px] {hoveredGif ? 'font-medium text-fg' : 'text-subtle'}">{hoveredGif?.title ?? 'Pick a GIF'}</span>
			{:else if hovered}
				{#if hovered.url}<MxcImage mxc={hovered.url} size={32} class="size-7 object-contain" />{:else}<span class="text-[26px] leading-none">{hovered.glyph}</span>{/if}
				<span class="min-w-0 truncate text-[14px] font-medium text-fg">{hovered.code ? `:${hovered.code}:` : hovered.name}</span>
			{:else}
				<span class="text-[13px] text-subtle">{stickerMode ? 'Pick a sticker' : 'Pick an emoji'}</span>
			{/if}
		</div>
		{/if}
	</div>
{/if}

<style>
	.picker {
		box-shadow:
			0 0 0 0.5px light-dark(rgb(0 0 0 / 0.08), rgb(255 255 255 / 0.1)),
			0 12px 40px -8px rgb(0 0 0 / 0.22),
			0 2px 8px rgb(0 0 0 / 0.06);
	}
	.tab {
		flex: 1;
		height: 36px;
		border-radius: 999px;
		font-size: 14px;
		font-weight: 600;
		color: var(--color-subtle);
		transition:
			background-color 100ms,
			color 100ms;
	}
	@media (hover: hover) {
		.tab:hover {
			color: var(--color-fg);
		}
	}
	.tab.on {
		color: var(--color-fg);
		background: var(--color-active);
	}
	.sections {
		scrollbar-width: none;
	}
	.sections::-webkit-scrollbar {
		display: none;
	}
	.sections.more {
		mask-image: linear-gradient(to right, #000 calc(100% - 32px), transparent);
	}
	/* They share the row, from 34px each down to 28px before it scrolls. */
	.section {
		display: grid;
		place-items: center;
		flex: 1 1 0;
		min-width: 28px;
		max-width: 34px;
		height: 34px;
		border-radius: 999px;
		color: var(--color-subtle);
		transition:
			background-color 100ms,
			color 100ms;
	}
	@media (hover: hover) {
		.section:hover {
			color: var(--color-fg);
			background: var(--color-hover);
		}
	}
	.section.on {
		color: var(--color-fg);
		background: var(--color-sunken);
	}
	/* A section's name stays at the top while its emoji scroll under it, on the picker's own surface. */
	.heading {
		position: sticky;
		top: 0;
		z-index: 1;
		display: flex;
		align-items: flex-end;
		height: 34px;
		padding: 0 4px 6px;
		background: var(--color-main);
		font-size: 12.5px;
		font-weight: 600;
		color: var(--color-subtle);
	}
	.cells {
		display: grid;
		grid-template-columns: repeat(8, 40px);
		justify-content: space-between;
	}
	.cells.stickers {
		grid-template-columns: repeat(4, 76px);
	}
	.cell {
		display: grid;
		place-items: center;
		width: 40px;
		height: 40px;
		border-radius: 12px;
		line-height: 1;
		transition:
			background-color 80ms,
			transform 120ms;
	}
	@media (hover: hover) {
		.cell:hover,
		.cell:focus-visible {
			background: var(--color-sunken);
			outline: none;
		}
	}
	.cell:active {
		transform: scale(0.9);
	}
	.cell.sticker {
		width: 76px;
		height: 76px;
		border-radius: 18px;
	}
</style>

<svelte:window onkeydown={(e) => { if (e.key === 'Escape' && picker.open) { e.preventDefault(); e.stopPropagation(); close(); } }} />
