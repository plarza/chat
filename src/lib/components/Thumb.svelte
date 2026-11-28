<script lang="ts">
	import { mediaUrl } from '#lib/client/media.ts';

	/** A small square thumbnail of a photo or video, for previews. */
	let { source, size, class: cls = '' }: { source: string; size: number; class?: string } = $props();

	let src = $state<string>();
	$effect(() => {
		let live = true;
		src = undefined;
		mediaUrl(source, { width: size * 2, height: size * 2 }).then((u) => live && (src = u)).catch(() => {});
		return () => (live = false);
	});
</script>

<span class="inline-block shrink-0 overflow-hidden rounded bg-hover align-middle {cls}" style="width:{size}px;height:{size}px">
	{#if src}<img {src} alt="" class="size-full object-cover" draggable="false" />{/if}
</span>
