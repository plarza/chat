<script lang="ts">
	import type { TContent } from '#lib/protocol.ts';
	import { bytes, duration } from '#lib/client/format.ts';
	import { download, mediaNow, mediaUrl } from '#lib/client/media.ts';
	import { whenNear } from '#lib/client/near.ts';
	import { untrack } from 'svelte';
	import { lightbox } from './Lightbox.svelte';

	let { content, progress, from }: { content: Extract<TContent, { type: 'media' }>; progress?: { current: number; total: number }; from?: { id: string; name: string; avatar?: string; ts?: number } } = $props();

	// Shown whole, scaled down to fit: wide screenshots stay wide and tall ones tall, never cropped.
	const MAX_W = 480;
	const MAX_H = 360;
	const m = $derived(content.media);
	const box = $derived.by(() => {
		const w = m.width || 320;
		const h = m.height || 240;
		const sticker = content.kind === 'sticker';
		const scale = Math.min(1, (sticker ? 200 : MAX_W) / w, (sticker ? 200 : MAX_H) / h);
		return { w: Math.max(1, Math.round(w * scale)), h: Math.max(1, Math.round(h * scale)) };
	});

	/** What's shown before it's opened: a picture whole or as a thumbnail, a video's still. */
	const still = $derived.by(() => {
		if (content.kind === 'image' || content.kind === 'sticker') {
			// Animated images and small files load whole; others as a server-side thumbnail.
			const whole = m.animated || (m.size !== undefined && m.size < 200_000) || m.mimetype === 'image/svg+xml';
			return whole ? { source: m.source, opts: { mimetype: m.mimetype } } : { source: m.thumbnail ?? m.source, opts: { width: box.w, height: box.h, mimetype: m.mimetype } };
		}
		if (content.kind === 'video' && m.thumbnail) return { source: m.thumbnail, opts: {} };
		return undefined;
	});

	// Already loaded (scrolling back, a room opened again): there on the first frame, no fade.
	const cached = untrack(() => (still ? mediaNow(still.source, still.opts) : undefined));
	let src = $state<string | undefined>(cached);
	let visible = $state(!!cached);
	let playing = $state<string>();
	let failed = $state(false);
	let loadingFull = $state(false);

	function lazy(el: HTMLElement) {
		const stop = whenNear(el, () => (visible = true));
		return { destroy: stop };
	}

	$effect(() => {
		if (!visible || !still) return;
		let live = true;
		mediaUrl(still.source, still.opts)
			.then((u) => live && (src = u))
			.catch(() => live && (failed = true));
		return () => (live = false);
	});

	async function play() {
		loadingFull = true;
		try {
			playing = await mediaUrl(m.source, { mimetype: m.mimetype });
		} catch {
			failed = true;
		} finally {
			loadingFull = false;
		}
	}

	function open() {
		lightbox.open = { source: m.source, mimetype: m.mimetype, filename: content.filename, preview: src, width: m.width, height: m.height, from };
	}

	const pct = $derived(progress && progress.total > 0 ? Math.round((progress.current / progress.total) * 100) : undefined);
</script>

{#snippet uploading()}
	{#if pct !== undefined && pct < 100}
		<div class="absolute inset-0 grid place-items-center bg-black/40">
			<div class="w-2/3 max-w-40">
				<div class="h-1.5 overflow-hidden rounded-full bg-white/25"><div class="h-full rounded-full bg-white transition-[width]" style="width:{pct}%"></div></div>
				<p class="mt-1.5 text-center text-xs font-medium text-white tabular-nums">{pct}%</p>
			</div>
		</div>
	{/if}
{/snippet}

{#if content.kind === 'image' || content.kind === 'sticker'}
	<button
		use:lazy
		class="relative mt-1 block overflow-hidden rounded-[18px] {content.kind === 'sticker' ? '' : 'bg-raised'}"
		style="width:{box.w}px;aspect-ratio:{box.w}/{box.h};max-width:100%"
		onclick={open}
		aria-label="Open {content.filename}"
	>
		{#if src}
			<img {src} alt={content.caption ?? content.filename} class="{src === cached ? '' : 'animate-fade'} size-full object-contain" draggable="false" decoding="async" />
		{:else if failed}
			<span class="grid size-full place-items-center text-subtle"><span class="icon-[lucide--image-off] size-6"></span></span>
		{:else}
			<span class="block size-full animate-pulse bg-hover"></span>
		{/if}
		{@render uploading()}
	</button>
{:else if content.kind === 'video'}
	<div use:lazy class="relative mt-1 overflow-hidden rounded-[18px] bg-black" style="width:{box.w}px;aspect-ratio:{box.w}/{box.h};max-width:100%">
		{#if playing}
			<!-- svelte-ignore a11y_media_has_caption -->
			<video src={playing} controls autoplay class="size-full" playsinline></video>
		{:else}
			{#if src}<img {src} alt="" class="size-full object-cover opacity-80" />{/if}
			<button class="absolute inset-0 grid place-items-center" onclick={play} aria-label="Play video">
				<span class="grid size-14 place-items-center rounded-full bg-black/55 text-white backdrop-blur transition-transform hover:scale-105">
					{#if loadingFull}<span class="icon-[lucide--loader-circle] size-6 animate-spin"></span>{:else}<span class="icon-[lucide--play] ml-0.5 size-6"></span>{/if}
				</span>
			</button>
			{#if m.durationMs}<span class="absolute right-2 bottom-2 rounded bg-black/60 px-1.5 text-xs text-white tabular-nums">{duration(m.durationMs)}</span>{/if}
		{/if}
		{@render uploading()}
	</div>
{:else if content.kind === 'audio' || content.kind === 'voice'}
	<div class="mt-1.5 flex h-14 w-full max-w-[360px] items-center gap-3 rounded-full border border-line pr-4 pl-2.5">
		{#if playing}
			<audio src={playing} controls autoplay class="h-9 w-full"></audio>
		{:else}
			<button class="grid size-9 shrink-0 place-items-center rounded-full bg-fg text-main transition-transform hover:scale-105" onclick={play} aria-label="Play">
				{#if loadingFull}<span class="icon-[lucide--loader-circle] size-4 animate-spin"></span>{:else}<span class="icon-[lucide--play] ml-0.5 size-4"></span>{/if}
			</button>
			<div class="min-w-0 flex-1">
				{#if content.waveform?.length}
					<div class="flex h-7 items-center gap-px">
						{#each content.waveform.filter((_, i) => i % Math.ceil(content.waveform!.length / 48) === 0) as v, i (i)}
							<span class="w-[3px] rounded-full bg-subtle/70" style="height:{Math.max(12, Math.min(100, v / 10.24))}%"></span>
						{/each}
					</div>
				{:else}
					<p class="truncate text-[13px] font-medium">{content.kind === 'voice' ? 'Voice message' : content.filename}</p>
				{/if}
				<p class="text-xs text-subtle tabular-nums">{duration(m.durationMs)} {bytes(m.size) ? `· ${bytes(m.size)}` : ''}</p>
			</div>
		{/if}
	</div>
{:else}
	<div class="mt-1.5 flex h-14 w-full max-w-[360px] items-center gap-3 rounded-full border border-line pr-2 pl-3">
		<span class="grid size-9 shrink-0 place-items-center rounded-full bg-raised text-muted"><span class="icon-[lucide--file-text] size-[18px]"></span></span>
		<div class="min-w-0 flex-1 leading-tight">
			<p class="truncate text-[13px] font-medium">{content.filename}</p>
			<p class="mt-0.5 text-xs text-subtle tabular-nums">{bytes(m.size)}{pct !== undefined && pct < 100 ? ` · ${pct}%` : ''}</p>
		</div>
		<button class="icon-btn" aria-label="Download" onclick={() => download(m.source, content.filename, m.mimetype)}>
			<span class="icon-[lucide--download] size-4"></span>
		</button>
	</div>
{/if}
