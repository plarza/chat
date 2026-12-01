<script lang="ts">
	import { avatarNow, avatarUrl } from '#lib/client/media.ts';
	import { untrack } from 'svelte';

	let { mxc, size, alt = '', class: cls = '' }: { mxc: string; size: number; alt?: string; class?: string } = $props();

	// Already loaded: on the first frame, so a custom emoji doesn't blink as its message redraws.
	let src = $state<string | undefined>(untrack(() => avatarNow(mxc, size)));
	$effect(() => {
		const now = avatarNow(mxc, size);
		src = now;
		if (now) return;
		let live = true;
		avatarUrl(mxc, size).then((u) => live && (src = u)).catch(() => {});
		return () => (live = false);
	});
</script>

{#if src}<img {src} {alt} title={alt || undefined} class={cls} draggable="false" decoding="async" />{:else}<span class="{cls} inline-block rounded bg-hover"></span>{/if}
