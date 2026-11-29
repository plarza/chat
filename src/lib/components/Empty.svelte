<script lang="ts">
	import type { Snippet } from 'svelte';

	/** An empty list or pane: what's (not) here, and what to do about it. */
	let { icon, title, hint, children }: { icon: string; title: string; hint?: string; children?: Snippet } = $props();
</script>

<div class="empty flex flex-col items-center px-6 py-14 text-center">
	<span class="grid size-11 place-items-center rounded-full bg-sunken text-subtle"><span class="{icon} size-5"></span></span>
	<p class="mt-3.5 text-[14.5px] font-medium text-fg">{title}</p>
	{#if hint}<p class="mt-1 max-w-[260px] text-[13px] leading-snug text-balance text-subtle">{hint}</p>{/if}
	{#if children}<div class="mt-4 flex flex-wrap justify-center gap-2">{@render children()}</div>{/if}
</div>

<style>
	@media (prefers-reduced-motion: no-preference) {
		.empty {
			animation: empty-in 320ms cubic-bezier(0.2, 0.8, 0.2, 1) both;
		}
	}
	@keyframes empty-in {
		from {
			opacity: 0;
			transform: translateY(4px);
		}
	}
</style>
