<script lang="ts" module>
	import type { Emote } from '#lib/client/emotes.svelte.ts';

	interface Open {
		x: number;
		y: number;
		/** Unicode emoji, or a custom one (then `emoji` is its mxc:// URL). */
		onpick: (emoji: string, custom?: Emote) => void;
		/** Offer this room's custom emoji (and stickers) too. */
		roomId?: string;
		stickers?: boolean;
	}
	export const picker = $state<{ open?: Open }>({});

	/** Open the picker anchored to an element. */
	export function pickEmoji(anchor: HTMLElement, onpick: (emoji: string, custom?: Emote) => void, opts: { roomId?: string; stickers?: boolean } = {}) {
		const r = anchor.getBoundingClientRect();
		picker.open = { x: r.right, y: r.top, onpick, ...opts };
	}
</script>

<script lang="ts">
	import { sheetOrVanish, vanish } from '#lib/client/motion.ts';
	import { GROUPS, loadEmoji, recentEmoji, searchEmoji, useEmoji, type Emoji } from '#lib/client/emoji.ts';
	import { emotes } from '#lib/client/emotes.svelte.ts';
	import MxcImage from './MxcImage.svelte';
	import { narrow, touch } from '#lib/client/native.ts';

	// Eight 40px cells a row inside a 16px margin; tall enough for six rows under the search and
	// the sections.
	const COLS = 8;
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

	const byGroup = $derived(GROUPS.map((g) => ({ ...g, emoji: all.filter((e) => e.group === g.id) })));
	const stickerMode = $derived(!!picker.open?.stickers);
	const packs = $derived(picker.open ? emotes.byPack(picker.open.roomId, stickerMode ? 'sticker' : 'emoticon') : []);
	const customResults = $derived.by(() => {
		const q = query.toLowerCase().trim();
		if (!q) return [];
		return packs.flatMap((p) => p.images).filter((e) => e.shortcode.toLowerCase().includes(q) || e.body?.toLowerCase().includes(q));
	});
	const results = $derived(query ? searchEmoji(all, query, 120) : []);
	const recent = $derived(picker.open ? recentEmoji() : []);
	const byUnicode = $derived(new Map(all.map((e) => [e.unicode, e])));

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
	function pickCustom(e: Emote) {
		picker.open?.onpick(e.url, e);
		close();
	}
	function close() {
		picker.open = undefined;
		query = '';
		hovered = undefined;
		current = undefined;
	}
	function jump(id: string) {
		const el = grid?.querySelector<HTMLElement>(`[data-section="${CSS.escape(id)}"]`);
		// The grid is the headers' offset parent: their offsetTop is already within it.
		if (el && grid) grid.scrollTo({ top: el.offsetTop });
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
				if (h.offsetTop <= top) id = h.dataset.section;
				else break;
			}
			current = id;
		});
	}
	$effect(() => {
		if (picker.open && !query && sections.length) queueMicrotask(spy);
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
	{@const sheet = narrow()}
	<div
		out:sheetOrVanish={sheet}
		class="picker fixed z-50 flex flex-col overflow-hidden bg-main {sheet ? 'animate-sheet inset-x-0 rounded-t-[26px] pb-[env(safe-area-inset-bottom)]' : 'animate-pop rounded-[26px]'}"
		style={sheet ? 'bottom:var(--keyboard,0px);height:min(460px,62dvh)' : `left:${pos.x}px;top:${pos.y}px;width:${W}px;height:${H}px`}
		role="dialog"
		aria-label={stickerMode ? 'Stickers' : 'Emoji'}
	>
		{#if sheet}<div class="mx-auto mt-2 h-[5px] w-9 shrink-0 rounded-full bg-line-strong" aria-hidden="true"></div>{/if}
		<div class="shrink-0 px-3 {sheet ? 'pt-2.5' : 'pt-3'}">
			<label class="flex h-10 items-center gap-2 rounded-full bg-sunken pr-2 pl-3.5 text-subtle focus-within:text-fg">
				<span class="icon-[lucide--search] size-4 shrink-0"></span>
				<!-- svelte-ignore a11y_autofocus -->
				<input
					class="h-full min-w-0 flex-1 bg-transparent text-[14.5px] text-fg outline-none placeholder:text-subtle"
					placeholder={stickerMode ? 'Search stickers' : 'Search emoji'}
					bind:value={query}
					autofocus={!touch}
					onkeydown={(e) => {
						if (e.key === 'Escape') close();
						if (e.key === 'Enter') {
							if (customResults[0]) pickCustom(customResults[0]);
							else if (results[0] && !stickerMode) pick(results[0].unicode);
						}
					}}
				/>
				{#if query}
					<button class="grid size-7 place-items-center rounded-full text-subtle hover:bg-active hover:text-fg" aria-label="Clear" onclick={() => (query = '')}><span class="icon-[lucide--x] size-4"></span></button>
				{/if}
			</label>
		</div>

		{#if !query && sections.length > 1}
			<nav class="sections flex shrink-0 items-center gap-0.5 overflow-x-auto px-3 pt-2 pb-1" aria-label="Sections">
				{#each sections as sec (sec.id)}
					<button class="section {current === sec.id ? 'on' : ''}" aria-label={sec.name} title={sec.name} onclick={() => jump(sec.id)}>
						{#if 'pack' in sec && sec.pack}
							<MxcImage mxc={sec.pack.pack.avatar ?? sec.pack.images[0].url} size={32} alt={sec.name} class="size-5 rounded-full object-cover" />
						{:else}
							<span class="{sec.icon} size-[17px]"></span>
						{/if}
					</button>
				{/each}
			</nav>
		{/if}

		<!-- svelte-ignore a11y_no_static_element_interactions -->
		<div bind:this={grid} class="scroll relative min-h-0 flex-1 px-4 pb-2" onscroll={spy} onpointerleave={() => (hovered = undefined)}>
			{#if stickerMode && !packs.length}
				<p class="px-6 py-16 text-center text-sm text-subtle">No stickers yet. Add some in Settings › Emoji.</p>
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
				{#if all.length && !results.length && !customResults.length}
					<p class="py-14 text-center text-[14px] text-subtle">No emoji for “{query}”</p>
				{/if}
			{:else}
				{#if recent.length && !stickerMode}
					{@render heading('recent', 'Recent')}
					<div class="cells">
						{#each recent as u (u)}
							{@const e = byUnicode.get(u)}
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
						<div class="cells" style="content-visibility:auto;contain-intrinsic-size:auto {Math.ceil(g.emoji.length / COLS) * 40}px">
							{#each g.emoji as e (e.unicode)}{@render cell(e)}{/each}
						</div>
					{/each}
				{/if}
			{/if}
		</div>

		<!-- What's under the pointer: big, with its name and shortcode. A finger has no "under", so
		     the sheet on a phone leaves it out and gives the grid the room. -->
		{#if !sheet}
		<div class="flex h-12 shrink-0 items-center gap-2.5 px-4">
			{#if hovered}
				{#if hovered.url}<MxcImage mxc={hovered.url} size={32} class="size-7 object-contain" />{:else}<span class="text-[26px] leading-none">{hovered.glyph}</span>{/if}
				<span class="min-w-0 flex-1 truncate text-[14px] font-medium text-fg">{hovered.name}</span>
				{#if hovered.code}<span class="shrink-0 truncate text-[12.5px] text-subtle">:{hovered.code}:</span>{/if}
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
	.sections {
		scrollbar-width: none;
		justify-content: space-between;
	}
	.sections::-webkit-scrollbar {
		display: none;
	}
	.section {
		display: grid;
		place-items: center;
		flex: none;
		width: 34px;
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
