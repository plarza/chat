<script lang="ts">
	import type { Snippet } from 'svelte';

	let {
		title,
		onclose,
		width = 440,
		children,
		footer,
		dismissable = true
	}: { title?: string; onclose: () => void; width?: number; children: Snippet; footer?: Snippet; dismissable?: boolean } = $props();

	let dialog = $state<HTMLDialogElement>();

	$effect(() => {
		dialog?.showModal();
	});
</script>

<dialog
	bind:this={dialog}
	class="floating animate-pop m-auto max-h-[min(720px,calc(100dvh-32px))] w-[calc(100vw-32px)] overflow-hidden p-0 text-fg backdrop:bg-black/60 backdrop:backdrop-blur-[2px]"
	style="max-width:{width}px"
	oncancel={(e) => {
		e.preventDefault();
		if (dismissable) onclose();
	}}
	onclick={(e) => {
		if (dismissable && e.target === dialog) onclose();
	}}
>
	<div class="flex max-h-[inherit] flex-col">
		{#if title}
			<header class="flex items-center gap-3 px-5 pt-5 pb-3">
				<h2 class="flex-1 text-lg font-semibold">{title}</h2>
				{#if dismissable}
					<button class="icon-btn -mr-2" aria-label="Close" onclick={onclose}><span class="icon-[lucide--x] size-5"></span></button>
				{/if}
			</header>
		{/if}
		<div class="scroll min-h-0 flex-1 px-5 pb-5 {title ? '' : 'pt-5'}">
			{@render children()}
		</div>
		{#if footer}
			<footer class="flex justify-end gap-2 border-t border-line bg-raised/50 px-5 py-3">
				{@render footer()}
			</footer>
		{/if}
	</div>
</dialog>
