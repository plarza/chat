<script lang="ts">
	// One colour picker for every colour choice (accent, name colour, bubbles): the palette's
	// eleven colours, two neutrals and a custom one, in two rows of seven. Picking the chosen colour again clears it.
	import { PALETTE } from '#lib/client/theme.svelte.ts';
	import { tip } from '#lib/client/tooltip.ts';

	let {
		isSelected,
		custom,
		onpick,
		label,
		look
	}: {
		/** Whether a palette colour is the chosen one. */
		isSelected: (hex: string) => boolean;
		/** The chosen colour when it isn't one of the palette's. */
		custom?: string;
		/** A colour, or undefined to clear the choice. */
		onpick: (hex: string | undefined) => void;
		label: string;
		/** How a swatch shows the colour, if not solid: a bubble with “Aa”, say. */
		look?: (hex: string) => { bg: string; fg: string };
	} = $props();
	const style = (hex: string) => (look ? `background:${look(hex).bg};color:${look(hex).fg}` : `background:${hex}`);
</script>

<span class="picker" role="radiogroup" aria-label={label}>
	{#each PALETTE as c (c.id)}
		{@const on = isSelected(c.id)}
		<button class="swatch {on ? 'on' : ''}" style={style(c.id)} role="radio" aria-checked={on} aria-label={c.name} use:tip={on ? `${c.name} · again to clear` : c.name} onclick={() => onpick(on ? undefined : c.id)}>{#if look}<span class="aa">Aa</span>{/if}</button>
	{/each}
	<label class="swatch custom {custom ? 'on' : ''}" style={custom ? style(custom) : ''} use:tip={custom ? 'Custom · pick another' : 'Custom colour'}>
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
