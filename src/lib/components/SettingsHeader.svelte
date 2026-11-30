<script lang="ts">
	// The top of a settings page: a round back button, and a close button where the settings are a
	// dialog. No title: each page opens on what it's about, so a title would only repeat it.
	let { title, onback, onclose }: { title: string; onback?: () => void; onclose?: () => void } = $props();
</script>

{#if onback || onclose}
	<header class="settings-head" aria-label={title}>
		{#if onback}<button class="round" aria-label="Back" onclick={onback}><span class="icon-[lucide--chevron-left] size-5"></span></button>{:else}<span></span>{/if}
		{#if onclose}<button class="round" aria-label="Close" onclick={onclose}><span class="icon-[lucide--x] size-[18px]"></span></button>{/if}
	</header>
{:else}
	<div class="h-3 shrink-0"></div>
{/if}

<style>
	.settings-head {
		display: flex;
		flex-shrink: 0;
		align-items: center;
		justify-content: space-between;
		height: 60px;
		padding: 0 16px;
	}
	.round {
		display: grid;
		width: 40px;
		height: 40px;
		place-items: center;
		border-radius: 999px;
		background: var(--color-sunken);
		color: var(--color-fg);
		transition: background-color 100ms, transform 120ms var(--ease-snap);
	}
	@media (hover: hover) {
		.round:hover {
			background: var(--color-active);
		}
	}
	.round:active {
		transform: scale(0.92);
	}
</style>
