<script lang="ts">
	import { fromAction } from 'svelte/attachments';
	// Your four reactions, in one row: tap one to swap it for another emoji, drag it to move it. The
	// first is what a double tap adds; the hover bar and the menu offer all four, then a + for any other.
	import { haptic } from '#lib/client/device.ts';
	import { reactions } from '#lib/client/reactions.svelte.ts';
	import { tip } from '#lib/client/tooltip.ts';
	import { pickEmoji } from './EmojiPicker.svelte';
	import MxcImage from './MxcImage.svelte';

	let row = $state<HTMLElement>();
	/** The slot being dragged, how far, and where it would land. */
	let drag = $state<{ from: number; dx: number; to: number }>();
	let start: { x: number; i: number; id: number; moved: boolean } | undefined;

	const step = () => {
		const slots = row?.querySelectorAll<HTMLElement>('[data-slot]');
		return slots && slots.length > 1 ? slots[1].offsetLeft - slots[0].offsetLeft : 48;
	};

	function down(e: PointerEvent, i: number) {
		if (e.button !== 0) return;
		start = { x: e.clientX, i, id: e.pointerId, moved: false };
	}
	function move(e: PointerEvent) {
		if (!start || e.pointerId !== start.id) return;
		const dx = e.clientX - start.x;
		if (!start.moved) {
			if (Math.abs(dx) < 6) return;
			start.moved = true;
			(e.currentTarget as HTMLElement).setPointerCapture(e.pointerId);
			haptic();
		}
		const to = Math.max(0, Math.min(reactions.list.length - 1, start.i + Math.round(dx / step())));
		if (drag && to !== drag.to) haptic();
		drag = { from: start.i, dx, to };
	}
	function up(e: PointerEvent, i: number) {
		if (!start || e.pointerId !== start.id) return;
		const s = start;
		start = undefined;
		if (s.moved && drag) {
			reactions.move(drag.from, drag.to);
			drag = undefined;
		} else pickEmoji(e.currentTarget as HTMLElement, (key) => reactions.replace(i, key));
	}
	function cancel() {
		start = undefined;
		drag = undefined;
	}
	/** Where a slot sits while another is dragged: the dragged one under the pointer, the rest making room. */
	function offset(i: number) {
		if (!drag) return 0;
		if (i === drag.from) return drag.dx;
		const s = step();
		if (drag.from < drag.to && i > drag.from && i <= drag.to) return -s;
		if (drag.from > drag.to && i < drag.from && i >= drag.to) return s;
		return 0;
	}
	function key(e: KeyboardEvent, i: number) {
		const to = e.key === 'ArrowLeft' ? i - 1 : e.key === 'ArrowRight' ? i + 1 : -1;
		if (!e.altKey || to < 0 || to >= reactions.list.length) return;
		e.preventDefault();
		reactions.move(i, to);
		requestAnimationFrame(() => row?.querySelectorAll<HTMLElement>('[data-slot]')[to]?.focus());
	}
</script>

<p class="label">Reactions</p>
<div class="settings-group px-3 py-3">
	<div bind:this={row} class="flex justify-between" data-no-swipe role="group" aria-label="Reactions">
		{#each reactions.list as r, i (r)}
			<button
				data-slot
				class="slot {drag?.from === i ? 'lifted' : ''} {drag ? '' : 'settle'}"
				style:transform="translateX({offset(i)}px)"
				aria-label="{i === 0 ? 'First reaction, added by a double tap' : `Reaction ${i + 1}`}: {r.startsWith('mxc://') ? 'custom emoji' : r}. Change it, or hold Alt and an arrow key to move it."
				{@attach fromAction(tip, () => (i === 0 ? 'Double tap adds this' : ''))}
				onpointerdown={(e) => down(e, i)}
				onpointermove={move}
				onpointerup={(e) => up(e, i)}
				onpointercancel={cancel}
				onkeydown={(e) => key(e, i)}
			>
				{#if r.startsWith('mxc://')}<MxcImage mxc={r} size={64} class="size-7 object-contain" />{:else}{r}{/if}
			</button>
		{/each}
	</div>
</div>

<style>
	.slot {
		display: grid;
		width: 46px;
		height: 46px;
		place-items: center;
		border-radius: 999px;
		background: var(--color-main);
		font-size: 25px;
		line-height: 1;
		touch-action: none;
		user-select: none;
		cursor: grab;
	}
	.slot.settle {
		transition: transform 200ms var(--ease-snap, ease-out);
	}
	.slot.lifted {
		position: relative;
		z-index: 1;
		cursor: grabbing;
		box-shadow: 0 6px 18px oklch(0 0 0 / 0.18);
		scale: 1.08;
	}
	@media (hover: hover) {
		.slot:hover {
			background: var(--color-active);
		}
	}
	@media (prefers-reduced-motion: reduce) {
		.slot.settle {
			transition: none;
		}
	}
</style>
