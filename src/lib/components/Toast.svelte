<script lang="ts" module>
	export { toast } from '#lib/client/feedback.svelte.ts';
</script>

<script lang="ts">
	import { dismissToast, toasts } from '#lib/client/feedback.svelte.ts';
</script>

<div class="pointer-events-none fixed inset-x-0 bottom-6 z-[70] max-md:bottom-[calc(env(safe-area-inset-bottom)+var(--keyboard,0px)+72px)] flex flex-col items-center gap-2" aria-live="polite">
	{#each toasts.items as t (t.id)}
		<div class="floating animate-pop pointer-events-auto flex h-9 items-center gap-2 rounded-full pl-4 text-[13px] font-medium {t.tone === 'danger' ? 'text-danger' : ''} {t.undo ? 'pr-1.5' : 'pr-4'}">
			<span class="{t.tone === 'danger' ? 'icon-[lucide--circle-alert]' : 'icon-[lucide--check]'} size-4 {t.tone === 'danger' ? '' : 'text-success'}"></span>
			{t.text}
			{#if t.undo}
				<button class="ml-1 h-7 rounded-full px-3 font-semibold text-fg hover:bg-hover" onclick={() => (t.undo?.(), dismissToast(t.id))}>Undo</button>
			{/if}
		</div>
	{/each}
</div>
