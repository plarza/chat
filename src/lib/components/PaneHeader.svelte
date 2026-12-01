<script lang="ts">
	// A pane's bar on a phone (thread, search, pinned messages, members), pushed over the
	// conversation like a screen: Back where the conversation's own Back is, so it doesn't move.
	// Beside a room on a wider screen there's none; the button that opened the pane says what it is.
	let { title, count, onback }: { title: string; count?: number; onback: () => void } = $props();
</script>

<header class="box-content flex h-14 shrink-0 items-center gap-1 pt-[env(safe-area-inset-top)] pr-2 pl-1 shadow-[0_1px_0_var(--color-line)] md:hidden">
	<button class="icon-btn -mr-0.5 w-8" aria-label="Back" onclick={onback}><span class="icon-[lucide--chevron-left] size-7 text-fg"></span></button>
	<h2 class="min-w-0 flex-1 truncate text-[17px] font-semibold tracking-[-0.015em]">
		{title}{#if count}<span class="ml-1.5 font-normal text-subtle tabular-nums">{count}</span>{/if}
	</h2>
</header>
