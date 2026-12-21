<script lang="ts" module>
	import { trending as fetchTrending, type Category, type Gif } from '#lib/client/gifs.ts';

	// The tiles change slowly: fetched once while the page is open, again after a failure.
	let home: Promise<{ categories: Category[]; preview?: Gif }> | undefined;
	function loadHome() {
		home ??= fetchTrending().catch((e) => {
			home = undefined;
			throw e;
		});
		return home;
	}
</script>

<script lang="ts">
	import { untrack } from 'svelte';
	import { columns, DEBOUNCE_MS, search, trendingGifs } from '#lib/client/gifs.ts';

	let {
		query = $bindable(),
		showTrending = $bindable(),
		first = $bindable(),
		onpick,
		onhover
	}: {
		query: string;
		showTrending: boolean;
		/** The first result, which Enter sends. */
		first?: Gif;
		onpick: (g: Gif) => void;
		onhover: (g?: Gif) => void;
	} = $props();

	let tiles = $state.raw<{ categories: Category[]; preview?: Gif }>();
	let results = $state.raw<Gif[]>();
	/** What `results` answer: a query, or the trending list. */
	let answered = $state<string>();
	let homeError = $state<string>();
	let searchError = $state<string>();
	let attempt = $state(0);

	$effect(() => {
		void attempt;
		let live = true;
		homeError = undefined;
		loadHome().then(
			(t) => live && (tiles = t),
			(e) => live && (homeError = (e as Error).message)
		);
		return () => (live = false);
	});

	const q = $derived(query.trim());
	const wanted = $derived(q ? `q:${q}` : showTrending ? 'trending' : undefined);
	$effect(() => {
		const key = wanted;
		void attempt;
		searchError = undefined;
		if (!key) return;
		const ctrl = new AbortController();
		const run = () =>
			(key === 'trending' ? trendingGifs(ctrl.signal) : search(key.slice(2), ctrl.signal)).then(
				(r) => {
					if (ctrl.signal.aborted) return;
					results = r;
					answered = key;
				},
				(e) => {
					if (ctrl.signal.aborted) return;
					results = undefined;
					answered = undefined;
					searchError = (e as Error).message;
				}
			);
		// Typing waits for a pause; a tile answers at once.
		const timer = key === 'trending' || untrack(() => answered) === undefined ? (run(), 0) : setTimeout(run, DEBOUNCE_MS);
		return () => {
			clearTimeout(timer);
			ctrl.abort();
		};
	});

	// The last answer stays up while the next one loads, so the grid never empties between them.
	const error = $derived(wanted ? searchError : homeError);
	const shown = $derived(wanted ? results : undefined);
	$effect(() => {
		first = answered === wanted ? results?.[0] : undefined;
	});
	const cols = $derived(shown ? columns(shown) : []);
</script>

{#if error}
	<div class="flex flex-col items-center gap-3 py-14">
		<p class="text-[14px] text-subtle">{error}</p>
		<button class="h-9 rounded-full bg-hover px-4 text-[14px] font-medium text-fg hover:bg-active" onclick={() => attempt++}>Retry</button>
	</div>
{:else if wanted}
	{#if shown && !shown.length && answered === wanted}
		<p class="py-14 text-center text-[14px] text-subtle">No GIFs for “{q}”</p>
	{:else if shown}
		<div class="flex gap-2 pt-2">
			{#each cols as col, i (i)}
				<div class="flex min-w-0 flex-1 flex-col gap-2">
					{#each col as g (g.id)}
						<button
							class="gif"
							aria-label={g.title}
							title={g.title}
							onclick={() => onpick(g)}
							onpointerenter={() => onhover(g)}
							onfocus={() => onhover(g)}
						>
							<img src={g.webp} alt="" width={g.width} height={g.height} loading="lazy" decoding="async" referrerpolicy="no-referrer" style:aspect-ratio="{g.width} / {g.height}" />
						</button>
					{/each}
				</div>
			{/each}
		</div>
	{/if}
{:else if tiles}
	<div class="grid grid-cols-2 gap-2 pt-2">
		{#if tiles.preview}
			<button class="tile" onclick={() => (showTrending = true)}>
				<img src={tiles.preview.webp} alt="" loading="lazy" decoding="async" referrerpolicy="no-referrer" />
				<span>Trending GIFs</span>
			</button>
		{/if}
		{#each tiles.categories as c (c.name)}
			<button class="tile" onclick={() => (query = c.name)}>
				<img src={c.src} alt="" loading="lazy" decoding="async" referrerpolicy="no-referrer" />
				<span>{c.name}</span>
			</button>
		{/each}
	</div>
{/if}

<style>
	.gif {
		display: block;
		width: 100%;
		overflow: hidden;
		border-radius: 12px;
		background: var(--color-sunken);
		transition: transform 120ms;
	}
	.gif img {
		display: block;
		width: 100%;
		height: auto;
	}
	@media (hover: hover) {
		.gif:hover,
		.gif:focus-visible {
			outline: 2px solid var(--color-fg);
			outline-offset: -2px;
		}
	}
	.gif:active,
	.tile:active {
		transform: scale(0.97);
	}
	.tile {
		position: relative;
		display: grid;
		place-items: center;
		height: 96px;
		overflow: hidden;
		border-radius: 12px;
		background: var(--color-sunken);
		transition: transform 120ms;
	}
	.tile img {
		position: absolute;
		inset: 0;
		width: 100%;
		height: 100%;
		object-fit: cover;
	}
	.tile::after {
		content: '';
		position: absolute;
		inset: 0;
		background: rgb(0 0 0 / 0.42);
		transition: background-color 100ms;
	}
	@media (hover: hover) {
		.tile:hover::after {
			background: rgb(0 0 0 / 0.28);
		}
	}
	.tile span {
		position: relative;
		z-index: 1;
		padding: 0 8px;
		font-size: 14px;
		font-weight: 600;
		color: #fff;
		text-transform: capitalize;
	}
</style>
