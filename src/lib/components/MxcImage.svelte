<script lang="ts">
	import { avatarUrl } from '#lib/client/media.ts';

	let { mxc, size, alt = '', class: cls = '' }: { mxc: string; size: number; alt?: string; class?: string } = $props();

	let src = $state<string>();
	$effect(() => {
		let live = true;
		src = undefined;
		avatarUrl(mxc, size).then((u) => live && (src = u)).catch(() => {});
		return () => (live = false);
	});
</script>

{#if src}<img {src} {alt} title={alt} class={cls} draggable="false" />{:else}<span class="{cls} inline-block rounded bg-hover"></span>{/if}
