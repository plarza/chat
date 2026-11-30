<script lang="ts">
	// One colour picker for every colour choice (accent, name colour, bubbles): the current theme's
	// eleven colours and two neutrals, then a custom one, in two rows of seven. A palette pick is
	// its place ('p:red'), so it follows the theme; picking the chosen one again clears it.
	import { theme } from '#lib/client/theme.svelte.ts';
	import { tip } from '#lib/client/tooltip.ts';

	let {
		value,
		onpick,
		label,
		look
	}: {
		/** The choice: 'p:<place>', '#rrggbb', or undefined for none. */
		value?: string;
		onpick: (value: string | undefined) => void;
		label: string;
		/** How a swatch shows its colour, if not solid: a bubble with “Aa”, say. */
		look?: (hex: string) => { bg: string; fg: string };
	} = $props();
	const style = (hex: string) => (look ? `background:${look(hex).bg};color:${look(hex).fg}` : `background:${hex}`);
	const custom = $derived(value?.startsWith('#') ? value : undefined);
</script>

<span class="picker" role="radiogroup" aria-label={label}>
	{#each theme.palette as c (c.id)}
		{@const on = value === `p:${c.id}`}
		<button class="swatch {on ? 'on' : ''}" style={style(c.hex)} role="radio" aria-checked={on} aria-label={c.name} use:tip={c.name} onclick={() => onpick(on ? undefined : `p:${c.id}`)}>{#if look}<span class="aa">Aa</span>{:else if on}<span class="tick icon-[lucide--check] size-3.5"></span>{/if}</button>
	{/each}
	<label class="swatch custom {custom ? 'on' : ''}" style={custom ? style(custom) : ''} use:tip={'Custom colour'}>
		{#if !custom}<span class="icon-[lucide--plus] size-3.5"></span>{:else if look}<span class="aa">Aa</span>{/if}
		<input type="color" aria-label="Custom colour" value={custom ?? '#5865f2'} onchange={(e) => onpick(e.currentTarget.value)} />
	</label>
</span>

<style>
	.picker {
		display: grid;
		grid-template-columns: repeat(7, 28px);
		gap: 8px;
		flex: none;
	}
	.swatch {
		position: relative;
		display: grid;
		place-items: center;
		width: 28px;
		height: 28px;
		border-radius: 999px;
		cursor: pointer;
		/* A faint edge, so the neutrals show on any surface. */
		--edge: inset 0 0 0 1px light-dark(rgb(0 0 0 / 0.1), rgb(255 255 255 / 0.16));
		box-shadow: var(--edge);
		transition:
			box-shadow 120ms,
			transform 120ms;
	}
	.swatch:hover {
		box-shadow:
			var(--edge),
			0 0 0 2px var(--swatch-bg, var(--color-main)),
			0 0 0 4px var(--color-line-strong);
	}
	.swatch:active {
		transform: scale(0.92);
	}
	.swatch.on {
		box-shadow:
			var(--edge),
			0 0 0 2px var(--swatch-bg, var(--color-main)),
			0 0 0 4px var(--color-fg);
	}
	.custom:not(.on) {
		color: var(--color-subtle);
		box-shadow: inset 0 0 0 1.5px var(--color-line-strong);
	}
	.custom:not(.on):hover {
		color: var(--color-fg);
	}
	/* The chosen colour carries a tick as well as its ring. */
	.tick {
		color: white;
		filter: drop-shadow(0 0 1px rgb(0 0 0 / 0.5));
	}
	.aa {
		font-size: 10px;
		font-weight: 650;
		line-height: 1;
	}
	.custom input {
		position: absolute;
		inset: 0;
		opacity: 0;
		cursor: pointer;
	}
</style>
