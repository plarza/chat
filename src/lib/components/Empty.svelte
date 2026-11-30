<script lang="ts">
	import type { Snippet } from 'svelte';

	/** An empty list or pane: what's (not) here, and what to do about it. */
	let { icon, title, hint, large = false, children }: { icon?: string; title: string; hint?: string; large?: boolean; children?: Snippet } = $props();
</script>

<div class="empty flex flex-col items-center px-6 py-14 text-center">
	{#if icon}<span class="mb-4 grid place-items-center rounded-full bg-sunken text-muted {large ? 'size-[72px]' : 'size-14'}"><span class="{icon} {large ? 'size-8' : 'size-6'}"></span></span>{/if}
	<p class="font-bold tracking-[-0.02em] text-fg {large ? 'text-[24px]' : 'text-[17px]'}">{title}</p>
	{#if hint}<p class="mt-1.5 max-w-[280px] leading-snug text-balance text-subtle {large ? 'text-[15px]' : 'text-[14px]'}">{hint}</p>{/if}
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
