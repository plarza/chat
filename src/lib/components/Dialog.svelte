<script lang="ts">
	import { fromAction } from 'svelte/attachments';
	/** Marks the scroll area while there's more of it below the fold. */
	function moreBelow(el: HTMLElement) {
		const check = () => el.toggleAttribute('data-more', el.scrollHeight - el.scrollTop - el.clientHeight > 1);
		const ro = new ResizeObserver(check);
		ro.observe(el);
		for (const c of el.children) ro.observe(c);
		el.addEventListener('scroll', check, { passive: true });
		check();
		return { destroy: () => (ro.disconnect(), el.removeEventListener('scroll', check)) };
	}

	import type { Snippet } from 'svelte';
	import { trackDialog } from '#lib/client/dialogs.svelte.ts';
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
	{@attach trackDialog}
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
			<header class="flex shrink-0 items-center gap-3 pt-4 pr-4 pb-2 pl-6">
				<h2 class="min-w-0 flex-1 truncate text-[22px] leading-tight font-bold tracking-[-0.025em]">{title}</h2>
				{#if dismissable}
					<button class="grid size-9 shrink-0 place-items-center rounded-full bg-sunken text-fg transition-[background-color,transform] duration-100 hover:bg-active active:scale-92" aria-label="Close" onclick={onclose}><span class="icon-[lucide--x] size-[18px]"></span></button>
				{/if}
			</header>
		{/if}
		<!-- More below: the last rows fade out rather than end on a hard cut. A field at the top
		     keeps its focus ring: the scroll area starts 4px above it, the header 4px shorter. -->
		<div class="scroll min-h-0 flex-1 px-6 pb-6 {title ? 'pt-1' : 'pt-6'}" {@attach fromAction(moreBelow)}>
			{@render children()}
		</div>
		{#if footer}
			<footer class="flex justify-end gap-2 px-6 pt-1 pb-6">
				{@render footer()}
			</footer>
		{/if}
	</div>
</dialog>

<style>
	/* Set from script (moreBelow), so Svelte can't see it's used: global, or it's dropped. */
	.scroll:global([data-more]) {
		mask-image: linear-gradient(to bottom, #000 calc(100% - 48px), transparent);
	}
</style>
