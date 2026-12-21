<script lang="ts">
	import { fromAction } from 'svelte/attachments';
	// One colour picker for every colour choice (accent, name colour, bubbles), in two rows of
	// seven: Default (what you get without choosing, drawn in that colour), the theme's hues and a
	// grey, then a custom colour. A palette pick is its place ('p:red'), so it follows the theme.
	import { theme } from '#lib/client/theme.svelte.ts';
	import { tip } from '#lib/client/tooltip.ts';

	let {
		value,
		onpick,
		label,
		fallback
	}: {
		/** The choice: 'p:<place>', '#rrggbb', or undefined for Default. */
		value?: string;
		onpick: (value: string | undefined) => void;
		label: string;
		/** The colour Default gives, as CSS. */
		fallback: string;
	} = $props();
	const custom = $derived(value?.startsWith('#') ? value : undefined);
</script>

<span class="picker" role="radiogroup" aria-label={label}>
	<button class="swatch {value ? '' : 'on'}" style:background={fallback} role="radio" aria-checked={!value} aria-label="Default" {@attach fromAction(tip, () => ('Default'))} onclick={() => onpick(undefined)}></button>
	{#each theme.choices as c (c.id)}
		{const on = $derived(value === `p:${c.id}`)}
		<button class="swatch {on ? 'on' : ''}" style:background={c.hex} role="radio" aria-checked={on} aria-label={c.name} {@attach fromAction(tip, () => (c.name))} onclick={() => onpick(`p:${c.id}`)}></button>
	{/each}
	<label class="swatch custom {custom ? 'on' : ''}" style:background={custom} {@attach fromAction(tip, () => ('Custom'))}>
		{#if !custom}<span class="icon-[lucide--plus] size-3.5"></span>{/if}
		<input type="color" role="radio" aria-checked={!!custom} aria-label="Custom" value={custom ?? '#5865f2'} onchange={(e) => onpick(e.currentTarget.value)} />
	</label>
</span>

<style>
	.picker {
		display: grid;
		grid-template-columns: repeat(7, 28px);
		justify-content: space-between;
		row-gap: 12px;
		width: 100%;
	}
	.swatch {
		position: relative;
		display: grid;
		place-items: center;
		width: 28px;
		height: 28px;
		border-radius: 999px;
		cursor: pointer;
		/* A faint edge, so colours near the surface's own still show. */
		--edge: inset 0 0 0 1px light-dark(rgb(0 0 0 / 0.1), rgb(255 255 255 / 0.16));
		box-shadow: var(--edge);
		transition:
			box-shadow 120ms,
			transform 120ms;
	}
	@media (hover: hover) {
		.swatch:hover {
			box-shadow:
				var(--edge),
				0 0 0 2px var(--swatch-bg, var(--color-sunken)),
				0 0 0 4px var(--color-line-strong);
		}
	}
	.swatch:active {
		transform: scale(0.92);
	}
	.swatch.on {
		box-shadow:
			var(--edge),
			0 0 0 2px var(--swatch-bg, var(--color-sunken)),
			0 0 0 4px var(--color-fg);
	}
	.custom:not(.on) {
		color: var(--color-subtle);
		box-shadow: inset 0 0 0 1.5px var(--color-line-strong);
	}
	.custom input {
		position: absolute;
		inset: 0;
		opacity: 0;
		cursor: pointer;
	}
</style>
