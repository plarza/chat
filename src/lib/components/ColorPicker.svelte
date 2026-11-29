<script lang="ts">
	// One colour picker for every colour choice (accent, name colour): the 11 colours of the
	// palette and a custom one, in two rows of six. Picking the chosen colour again clears it.
	import { PALETTE } from '#lib/client/theme.svelte.ts';
	import { tip } from '#lib/client/tooltip.ts';

	let {
		isSelected,
		custom,
		onpick,
		label
	}: {
		/** Whether a palette colour is the chosen one. */
		isSelected: (hex: string) => boolean;
		/** The chosen colour when it isn't one of the palette's. */
		custom?: string;
		/** A colour, or undefined to clear the choice. */
		onpick: (hex: string | undefined) => void;
		label: string;
	} = $props();
</script>

<span class="picker" role="radiogroup" aria-label={label}>
	{#each PALETTE as c (c.id)}
		{@const on = isSelected(c.id)}
		<button class="swatch {on ? 'on' : ''}" style="background:{c.id}" role="radio" aria-checked={on} aria-label={c.name} use:tip={on ? `${c.name} · again to clear` : c.name} onclick={() => onpick(on ? undefined : c.id)}></button>
	{/each}
	<label class="swatch custom {custom ? 'on' : ''}" style={custom ? `background:${custom}` : ''} use:tip={custom ? 'Custom · pick another' : 'Custom colour'}>
		{#if !custom}<span class="icon-[lucide--plus] size-3.5"></span>{/if}
		<input type="color" aria-label="Custom colour" value={custom ?? '#5865f2'} onchange={(e) => onpick(e.currentTarget.value)} />
	</label>
</span>

<style>
	.picker {
		display: grid;
		grid-template-columns: repeat(6, 28px);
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
		transition:
			box-shadow 120ms,
			transform 120ms;
	}
	.swatch:hover {
		box-shadow:
			0 0 0 2px var(--swatch-bg, var(--color-main)),
			0 0 0 4px var(--color-line-strong);
	}
	.swatch:active {
		transform: scale(0.92);
	}
	.swatch.on {
		box-shadow:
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
	.custom input {
		position: absolute;
		inset: 0;
		opacity: 0;
		cursor: pointer;
	}
</style>
