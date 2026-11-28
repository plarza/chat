<script lang="ts" module>
	export const lightbox = $state<{
		open?: { source: string; mimetype?: string; filename: string; preview?: string; width?: number; height?: number };
	}>({});
</script>

<script lang="ts">
	import { download, mediaUrl } from '#lib/client/media.ts';

	let full = $state<string>();

	$effect(() => {
		const o = lightbox.open;
		full = undefined;
		if (!o) return;
		let live = true;
		mediaUrl(o.source, { mimetype: o.mimetype }).then((u) => live && (full = u));
		return () => (live = false);
	});

	const close = () => (lightbox.open = undefined);
</script>

<svelte:window onkeydown={(e) => e.key === 'Escape' && lightbox.open && close()} />

{#if lightbox.open}
	{@const o = lightbox.open}
	<!-- svelte-ignore a11y_click_events_have_key_events, a11y_no_static_element_interactions -->
	<div class="animate-fade fixed inset-0 z-50 flex flex-col bg-black/95 backdrop-blur-sm" onclick={close}>
		<header class="flex h-14 shrink-0 items-center gap-2 px-4 text-white">
			<p class="min-w-0 flex-1 truncate text-sm">{o.filename}</p>
			<button class="icon-btn text-white/80 hover:text-white" title="Download" onclick={(e) => (e.stopPropagation(), download(o.source, o.filename, o.mimetype))}>
				<span class="icon-[lucide--download] size-5"></span>
			</button>
			<button class="icon-btn text-white/80 hover:text-white" title="Close" onclick={close}><span class="icon-[lucide--x] size-5"></span></button>
		</header>
		<div class="grid min-h-0 flex-1 place-items-center p-4 pt-0">
			<!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
			<img
				src={full ?? o.preview}
				alt={o.filename}
				class="animate-pop max-h-[calc(100dvh-72px)] max-w-[calc(100vw-32px)] rounded object-contain {full ? '' : 'blur-sm'}"
				style={o.width && o.height ? `aspect-ratio:${o.width}/${o.height}` : ''}
				onclick={(e) => e.stopPropagation()}
			/>
		</div>
	</div>
{/if}
