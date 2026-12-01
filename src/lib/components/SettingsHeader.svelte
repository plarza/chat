<script lang="ts">
	// The top of a settings page, as the iPhone app's: a round back button, the page's name in the
	// middle, and a close button where the settings are a dialog.
	let { title, onback, onclose }: { title: string; onback?: () => void; onclose?: () => void } = $props();
</script>

{#if onback || onclose}
	<header class="settings-head">
		{#if onback}<button class="round" aria-label="Back" onclick={onback}><span class="icon-[lucide--chevron-left] size-5"></span></button>{:else}<span></span>{/if}
		<h2 class="title">{title}</h2>
		{#if onclose}<button class="round" aria-label="Close" onclick={onclose}><span class="icon-[lucide--x] size-[18px]"></span></button>{:else}<span></span>{/if}
	</header>
{:else}
	<div class="h-3 shrink-0"></div>
{/if}

<style>
	.settings-head {
		display: grid;
		flex-shrink: 0;
		grid-template-columns: 40px minmax(0, 1fr) 40px;
		align-items: center;
		gap: 8px;
		height: 60px;
		padding: 0 16px;
	}
	.title {
		overflow: hidden;
		font-size: 16px;
		font-weight: 600;
		letter-spacing: -0.012em;
		text-align: center;
		text-overflow: ellipsis;
		white-space: nowrap;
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
