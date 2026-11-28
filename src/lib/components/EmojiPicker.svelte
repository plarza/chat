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
	import { GROUPS, loadEmoji, recentEmoji, searchEmoji, useEmoji, type Emoji } from '#lib/client/emoji.ts';
	import { emotes } from '#lib/client/emotes.svelte.ts';
	import MxcImage from './MxcImage.svelte';
	import { narrow, touch } from '#lib/client/native.ts';

	const W = 352;
	const H = 400;

	let all = $state.raw<Emoji[]>([]);
	let query = $state('');
	let hovered = $state<Emoji>();
	let grid = $state<HTMLDivElement>();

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
	}
	function jump(id: number) {
		grid?.querySelector(`[data-group="${id}"]`)?.scrollIntoView({ block: 'start' });
	}
	function jumpPack(id: string) {
		grid?.querySelector(`[data-pack="${CSS.escape(id)}"]`)?.scrollIntoView({ block: 'start' });
	}
</script>

{#if picker.open}
	<!-- svelte-ignore a11y_no_static_element_interactions -->
	<div class="fixed inset-0 z-50 {narrow() ? 'animate-backdrop bg-black/30' : ''}" onpointerdown={close}></div>
	{@const sheet = narrow()}
	<div
		class="floating fixed z-50 flex flex-col overflow-hidden {sheet ? 'animate-sheet inset-x-0 rounded-b-none pb-[env(safe-area-inset-bottom)]' : 'animate-pop'}"
		style={sheet ? 'bottom:var(--keyboard,0px);height:min(440px,60dvh)' : `left:${pos.x}px;top:${pos.y}px;width:${W}px;height:${H}px`}
		role="dialog"
		aria-label={stickerMode ? 'Stickers' : 'Emoji'}
	>
		<div class="flex items-center gap-2 border-b border-line px-3">
			<span class="icon-[lucide--search] size-4 text-subtle"></span>
			<!-- svelte-ignore a11y_autofocus -->
			<input
				class="h-11 flex-1 bg-transparent text-sm outline-none placeholder:text-subtle"
				placeholder="Search"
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
		</div>
		{#if !query && (!stickerMode || packs.length > 1)}
			<div class="flex gap-0.5 overflow-x-auto border-b border-line px-1.5 py-1 {stickerMode ? '' : 'justify-between'}">
				{#each packs as p (p.pack.id)}
					<button class="grid size-7 shrink-0 place-items-center rounded-md hover:bg-hover" aria-label={p.pack.name} title={p.pack.name} onclick={() => jumpPack(p.pack.id)}>
						<MxcImage mxc={p.pack.avatar ?? p.images[0].url} size={32} alt={p.pack.name} class="size-5 rounded object-contain" />
					</button>
				{/each}
				{#if !stickerMode}
					{#each GROUPS as g (g.id)}
						<button class="icon-btn size-7 shrink-0 rounded-md" aria-label={g.name} onclick={() => jump(g.id)}><span class="{g.icon} size-4"></span></button>
					{/each}
				{/if}
			</div>
		{/if}
		<div bind:this={grid} class="scroll min-h-0 flex-1 px-2 pb-2">
			{#snippet cell(e: Emoji)}
				<button
					class="grid size-9 place-items-center rounded-md text-[22px] leading-none hover:bg-hover"
					title={e.shortcodes[0] ? `:${e.shortcodes[0]}:` : e.label}
					onclick={() => pick(e.unicode)}
					onpointerenter={() => (hovered = e)}>{e.unicode}</button
				>
			{/snippet}
			{#snippet custom(e: Emote)}
				<button
					class="grid place-items-center rounded-md hover:bg-hover {stickerMode ? 'size-20' : 'size-9'}"
					title=":{e.shortcode}:"
					onclick={() => pickCustom(e)}
					onpointerenter={() => (hovered = { unicode: '', label: e.shortcode, shortcodes: [e.shortcode], group: -1, url: e.url } as never)}
				>
					<MxcImage mxc={e.url} size={stickerMode ? 96 : 32} alt=":{e.shortcode}:" class={stickerMode ? 'size-[72px] object-contain' : 'size-7 object-contain'} />
				</button>
			{/snippet}
			{#if stickerMode && !packs.length}
				<p class="px-6 py-16 text-center text-sm text-subtle">No stickers yet. Add some in Settings › Emoji.</p>
			{:else if query}
				{#if customResults.length}
					<div class="grid pt-2 {stickerMode ? 'grid-cols-4' : 'grid-cols-9'}">
						{#each customResults as e (e.pack + e.shortcode)}{@render custom(e)}{/each}
					</div>
				{/if}
				{#if !stickerMode}
					<div class="grid grid-cols-9 pt-2">
						{#each results as e (e.unicode)}{@render cell(e)}{/each}
					</div>
				{/if}
				{#if all.length && !results.length && !customResults.length}<p class="py-8 text-center text-sm text-subtle">Nothing found</p>{/if}
			{:else if stickerMode}
				{#each packs as p (p.pack.id)}
					<p class="label sticky top-0 bg-float py-2" data-pack={p.pack.id}>{p.pack.name}</p>
					<div class="grid grid-cols-4">
						{#each p.images as e (e.shortcode)}{@render custom(e)}{/each}
					</div>
				{/each}
			{:else}
				{#if recent.length}
					<p class="label sticky top-0 bg-float py-2">Recent</p>
					<div class="grid grid-cols-9">
						{#each recent as u (u)}
							<button class="grid size-9 place-items-center rounded-md text-[22px] leading-none hover:bg-hover" onclick={() => pick(u)}>{u}</button>
						{/each}
					</div>
				{/if}
				{#each packs as p (p.pack.id)}
					<p class="label sticky top-0 bg-float py-2" data-pack={p.pack.id}>{p.pack.name}</p>
					<div class="grid grid-cols-9">
						{#each p.images as e (e.shortcode)}{@render custom(e)}{/each}
					</div>
				{/each}
				{#each byGroup as g (g.id)}
					<p class="label sticky top-0 bg-float py-2" data-group={g.id}>{g.name}</p>
					<div class="grid grid-cols-9" style="content-visibility:auto;contain-intrinsic-size:auto {Math.ceil(g.emoji.length / 9) * 36}px">
						{#each g.emoji as e (e.unicode)}{@render cell(e)}{/each}
					</div>
				{/each}
			{/if}
		</div>
		<div class="flex h-10 items-center gap-2 border-t border-line px-3 text-sm">
			{#if hovered && (hovered as { url?: string }).url}
				<MxcImage mxc={(hovered as unknown as { url: string }).url} size={32} class="size-6 object-contain" />
				<span class="truncate text-muted">:{hovered.shortcodes[0]}:</span>
			{:else if hovered}
				<span class="text-xl">{hovered.unicode}</span>
				<span class="truncate text-muted">{hovered.shortcodes[0] ? `:${hovered.shortcodes[0]}:` : hovered.label}</span>
			{/if}
		</div>
	</div>
{/if}
