<script lang="ts">
	// The top of every settings page, as on iPhone: the title centred, a round back button on a
	// page, and a close button on the first one where the settings are a dialog.
	let { title, onback, onclose }: { title: string; onback?: () => void; onclose?: () => void } = $props();
</script>

<header class="settings-head">
	{#if onback}<button class="round" aria-label="Back" onclick={onback}><span class="icon-[lucide--chevron-left] size-5"></span></button>{:else}<span></span>{/if}
	<h2 class="truncate">{title}</h2>
	{#if onclose}<button class="round" aria-label="Close" onclick={onclose}><span class="icon-[lucide--x] size-[18px]"></span></button>{:else}<span></span>{/if}
</header>

<style>
	.settings-head {
		display: grid;
		grid-template-columns: 40px 1fr 40px;
		flex-shrink: 0;
		align-items: center;
		height: 56px;
		padding: 0 16px;
	}
	h2 {
		text-align: center;
		font-size: 16px;
		font-weight: 600;
		letter-spacing: -0.015em;
	}
	.round {
		display: grid;
		width: 40px;
		height: 40px;
		place-items: center;
		border-radius: 999px;
		background: var(--color-sunken);
		color: var(--color-fg);
		transition: background-color 100ms;
	}
	.round:hover {
		background: var(--color-active);
	}
</style>
