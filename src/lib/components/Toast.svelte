<script lang="ts" module>
	export { toast } from '#lib/client/feedback.svelte.ts';
</script>

<script lang="ts">
	import { dismissToast, toasts } from '#lib/client/feedback.svelte.ts';
	import { flip, vanish } from '#lib/client/motion.ts';
</script>

<div class="pointer-events-none fixed inset-x-0 bottom-[84px] z-[70] px-4 max-md:bottom-[calc(env(safe-area-inset-bottom)+var(--keyboard,0px)+72px)] flex flex-col items-center gap-2" aria-live="polite">
	{#each toasts.items as t (t.id)}
		<div animate:flip out:vanish={{ y: 6, duration: 140 }} class="floating animate-toast pointer-events-auto flex min-h-9 max-w-[480px] items-center gap-2 rounded-[18px] py-1.5 pl-3.5 text-[13px] leading-snug font-medium {t.tone === 'danger' ? 'text-danger' : ''} {t.undo ? 'pr-1.5' : 'pr-4'}" role={t.tone === 'danger' ? 'alert' : 'status'}>
			<span class="{t.tone === 'danger' ? 'icon-[lucide--circle-alert]' : 'icon-[lucide--check]'} size-4 shrink-0 {t.tone === 'danger' ? '' : 'text-success'}"></span>
			<span class="min-w-0 line-clamp-3 break-words">{t.text}</span>
			{#if t.undo}
				<button class="ml-1 h-7 shrink-0 rounded-full px-3 font-semibold text-fg hover:bg-hover" onclick={() => (t.undo?.(), dismissToast(t.id))}>Undo</button>
			{/if}
		</div>
	{/each}
</div>
