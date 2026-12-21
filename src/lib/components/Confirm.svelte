<script lang="ts">
	import { asking } from '#lib/client/feedback.svelte.ts';
	import Dialog from './Dialog.svelte';

	function answer(ok: boolean) {
		asking.ask?.resolve(ok);
		asking.ask = undefined;
	}
</script>

{#if asking.ask}
	{const a = $derived(asking.ask)}
	<Dialog title={a.title} width={420} onclose={() => answer(false)}>
		{#if a.body}<p class="text-[15px] leading-relaxed text-muted">{a.body}</p>{/if}
		{#snippet footer()}
			<button class="btn-soft" onclick={() => answer(false)}>Cancel</button>
			<!-- Return confirms, unless it can't be undone: then it's a deliberate press. -->
			<!-- svelte-ignore a11y_autofocus -->
			<button class={a.danger ? 'btn-danger-solid' : 'btn-primary'} autofocus={!a.danger} onclick={() => answer(true)}>{a.action}</button>
		{/snippet}
	</Dialog>
{/if}
