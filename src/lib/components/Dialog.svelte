<script lang="ts">
	import type { Snippet } from 'svelte';
	import { dialogOut } from '#lib/client/motion.ts';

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
		if (!dialog) return;
		dialog.showModal();
		// The dialog takes focus itself (not its first button), unless a field in it asks for it.
		const asked = [...dialog.querySelectorAll<HTMLElement>('[autofocus]')].filter((el) => !el.hasAttribute('data-dialog-focus'));
		asked.at(-1)?.focus();
	});
</script>

<dialog
	bind:this={dialog}
	out:dialogOut|global
	class="m-auto rounded-[26px] bg-float shadow-[var(--shadow-float)] max-h-[calc(100dvh-32px)] w-[calc(100vw-32px)] overflow-hidden p-0 text-fg backdrop:bg-black/50 backdrop:backdrop-blur-[1px] md:animate-pop max-md:animate-sheet max-md:mx-0 max-md:mt-auto max-md:mb-[var(--keyboard,0px)] max-md:max-h-[calc(100dvh-env(safe-area-inset-top)-8px-var(--keyboard,0px))] max-md:w-full max-md:!max-w-none max-md:rounded-b-none max-md:pb-[env(safe-area-inset-bottom)] in-data-keyboard:max-md:pb-0"
	style="max-width:{width}px"
	oncancel={(e) => {
		e.preventDefault();
		if (dismissable) onclose();
	}}
	onclick={(e) => {
		if (dismissable && e.target === dialog) onclose();
	}}
>
	<!-- Take initial focus here, not on the first control. -->
	<!-- svelte-ignore a11y_autofocus -->
	<div class="flex max-h-[inherit] flex-col outline-none" tabindex="-1" autofocus data-dialog-focus>
		{#if title}
			<header class="flex h-14 shrink-0 items-center gap-3 pr-3 pl-5">
				<h2 class="flex-1 text-[15px] font-semibold tracking-tight">{title}</h2>
				{#if dismissable}
					<button class="icon-btn" aria-label="Close" onclick={onclose}><span class="icon-[lucide--x] size-[18px]"></span></button>
				{/if}
			</header>
		{/if}
		<div class="scroll min-h-0 flex-1 px-5 pb-5 {title ? '' : 'pt-5'}">
			{@render children()}
		</div>
		{#if footer}
			<footer class="flex justify-end gap-2 px-5 pt-1 pb-5">
				{@render footer()}
			</footer>
		{/if}
	</div>
</dialog>
