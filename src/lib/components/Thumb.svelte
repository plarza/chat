<script lang="ts">
	import { mediaNow, mediaUrl } from '#lib/client/media.ts';
	import { whenNear } from '#lib/client/near.ts';
	import { untrack } from 'svelte';

	/** A small square thumbnail of a photo or video, for previews. */
	let { source, size, class: cls = '' }: { source: string; size: number; class?: string } = $props();

	const opts = $derived({ width: size, height: size });
	let el = $state<HTMLElement>();
	let near = $state(false);
	$effect(() => el && whenNear(el, () => (near = true)));
	let src = $state<string | undefined>(untrack(() => mediaNow(source, opts)));
	$effect(() => {
		const now = mediaNow(source, opts);
		src = now;
		if (now || !near) return;
		let live = true;
		mediaUrl(source, opts).then((u) => live && (src = u)).catch(() => {});
		return () => (live = false);
	});
</script>

<span bind:this={el} class="inline-block shrink-0 overflow-hidden rounded-[5px] bg-hover align-middle {cls}" style="width:{size}px;height:{size}px">
	{#if src}<img {src} alt="" class="size-full object-cover" draggable="false" decoding="async" />{/if}
</span>
