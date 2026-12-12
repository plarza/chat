<script lang="ts">
	import { whenNear } from '#lib/client/near.ts';
	import type { MessageSearch } from '#lib/client/search.svelte.ts';

	let { messages }: { messages: MessageSearch } = $props();
</script>

{#if messages.status === 'more'}
	<div {@attach (el) => whenNear(el, () => void messages.load())}></div>
{:else if messages.status === 'loading'}
	<div role="status" aria-label="Searching messages" class="flex justify-center py-4 text-subtle"><span class="icon-[lucide--loader-circle] size-5 animate-spin"></span></div>
{:else if messages.status === 'failed'}
	<button class="btn-soft w-full" onclick={() => messages.load()}>Retry message search</button>
{/if}
