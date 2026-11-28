<script lang="ts" module>
	interface Item {
		id: number;
		text: string;
		tone: 'default' | 'danger';
	}
	let next = 0;
	export const toasts = $state<{ items: Item[] }>({ items: [] });

	/** Show a short confirmation (or error) at the bottom of the screen. */
	export function toast(text: string, tone: Item['tone'] = 'default') {
		const id = next++;
		toasts.items = [...toasts.items, { id, text, tone }];
		setTimeout(() => (toasts.items = toasts.items.filter((t) => t.id !== id)), 2600);
	}
</script>

<div class="pointer-events-none fixed inset-x-0 bottom-6 z-[70] flex flex-col items-center gap-2" aria-live="polite">
	{#each toasts.items as t (t.id)}
		<div class="floating animate-pop flex h-9 items-center gap-2 rounded-full px-4 text-[13px] font-medium {t.tone === 'danger' ? 'text-danger' : ''}">
			<span class="{t.tone === 'danger' ? 'icon-[lucide--circle-alert]' : 'icon-[lucide--check]'} size-4 {t.tone === 'danger' ? '' : 'text-success'}"></span>
			{t.text}
		</div>
	{/each}
</div>
