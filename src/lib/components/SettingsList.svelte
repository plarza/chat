<script lang="ts" module>
	export interface SettingsEntry {
		id: string;
		label: string;
		icon: string;
		/** What's set there, on the right. */
		detail?: string;
		warn?: boolean;
		danger?: boolean;
		run: () => void;
	}
</script>

<script lang="ts">
	// Settings' menu: every page in one block, each row an icon, its name and a chevron.
	let { items }: { items: SettingsEntry[] } = $props();
</script>

<nav class="settings-group list" aria-label="Settings sections">
	{#each items as i (i.id)}
		<button class="setting entry {i.danger ? 'danger' : ''}" onclick={i.run}>
			<span class="icon"><span class="{i.icon} size-[18px]"></span></span>
			<span class="min-w-0 flex-1 truncate text-left">{i.label}</span>
			{#if i.detail}<span class="shrink-0 text-[14px] {i.warn ? 'text-warning' : 'text-subtle'}">{i.detail}</span>{/if}
			{#if !i.danger}<span class="icon-[lucide--chevron-right] size-4 shrink-0 text-subtle"></span>{/if}
		</button>
	{/each}
</nav>

<style>
	.entry {
		position: relative;
		width: 100%;
		justify-content: flex-start;
		font-size: 16px;
	}
	.icon {
		display: grid;
		width: 26px;
		flex-shrink: 0;
		place-items: center;
		color: var(--color-muted);
	}
	.danger,
	.danger .icon {
		color: var(--color-danger);
	}
	/* Hairlines start where the names do, past the icons. */
	.list > .entry + .entry {
		border-top: 0;
	}
	.list > .entry + .entry::before {
		content: '';
		position: absolute;
		top: 0;
		right: 0;
		left: 54px;
		height: 1px;
		background: var(--color-line);
	}
</style>
