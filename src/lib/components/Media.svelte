<script lang="ts">
	import { fromAction } from 'svelte/attachments';
	import type { TContent } from '#lib/protocol.ts';
	import { bytes, duration } from '#lib/client/format.ts';
	import { download, mediaBlob, mediaNow } from '#lib/client/media.ts';
	import { loadPicture, pictures, type LoadedPicture } from '#lib/client/picture.ts';
	import { whenNear } from '#lib/client/near.ts';
	import { onDestroy, untrack } from 'svelte';
	import { lightbox } from './Lightbox.svelte';

	let { content, progress, from, cell = false }: { content: Extract<TContent, { type: 'media' }>; progress?: { current: number; total: number }; from?: { id: string; name: string; avatar?: string; ts?: number }; /** Fills a tile of a grid, cropped to it. */ cell?: boolean } = $props();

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

	// Progress ticks replace the message object without changing the attachments.
	const source = $derived(m.source);
	const mime = $derived(m.mimetype);
	const thumb = $derived(m.thumbnail);
	const size = $derived(m.size);
	const animated = $derived(m.animated);
	const width = $derived(box.w);
	const height = $derived(box.h);
	const video = $derived(content.kind === 'video');
	const choices = $derived(pictures({ source, mimetype: mime, thumbnail: thumb, size, animated }, { width, height }, video));
	const still = $derived(choices[0]);

	// Already loaded (scrolling back, a room opened again): there on the first frame, no fade.
	const cached = untrack(() => (still ? mediaNow(still.source, still.opts) : undefined));
	let src = $state<string | undefined>(cached);
	let attempt = $state(0);
	let visible = $state(!!cached);
	let playing = $state<string>();
	let failed = $state(false);
	let loadingFull = $state(false);

	function lazy(el: HTMLElement) {
		const stop = whenNear(el, () => (visible = true));
		return { destroy: stop };
	}

	let owned: LoadedPicture | undefined;
	function replacePicture(next?: LoadedPicture) {
		owned?.release();
		owned = next;
		src = next?.url;
	}
	onDestroy(() => owned?.release());

	$effect(() => {
		if (!visible) return;
		const reload = attempt > 0;
		const candidates = choices;
		failed = false;
		let live = true;
		void (async () => {
			for (const pic of candidates) {
				try {
					const next = await loadPicture(pic, reload);
					if (!live) next.release();
					else replacePicture(next);
					return;
				} catch {
					if (!live) return;
				}
			}
			replacePicture();
			failed = candidates.length > 0;
		})();
		return () => (live = false);
	});

	let requested = $state<'open' | 'retry'>();
	let playbackError = $state(false);
	function play() {
		requested = playbackError ? 'retry' : 'open';
		playbackError = false;
	}
	// Only mounted after the user pressed Play. Leave native controls available
	// if the browser requires another gesture after the download.
	function startPlayback(player: HTMLMediaElement) {
		void player.play().catch(() => {});
	}
	function playbackFailed() {
		playbackError = true;
		requested = undefined;
	}

	$effect(() => {
		if (!requested) return;
		let live = true;
		let url: string | undefined;
		loadingFull = true;
		mediaBlob(source, { mimetype: mime, reload: requested === 'retry' }).then(
			(blob) => {
				if (!live) return;
				playing = url = URL.createObjectURL(blob);
				loadingFull = false;
			},
			() => live && playbackFailed()
		);
		return () => {
			live = false;
			loadingFull = false;
			playing = undefined;
			if (url) URL.revokeObjectURL(url);
		};
	});

	function open() {
		lightbox.open = { source: m.source, mimetype: m.mimetype, filename: content.filename, caption: content.caption, preview: src, width: m.width, height: m.height, from };
	}

	const pct = $derived(progress && progress.total > 0 && progress.current < progress.total
		? Math.floor((progress.current / progress.total) * 100) : undefined);
</script>

{#snippet recovery()}
	<div class="flex flex-wrap items-center justify-center gap-x-3 gap-y-1 text-sm">
		<span>Can’t play this file</span>
		<button class="underline" onclick={play}>Retry</button>
		<button class="underline" onclick={() => download(m.source, content.filename, m.mimetype)}>Download</button>
	</div>
{/snippet}

{#snippet uploading()}
	{#if pct !== undefined}
		<div class="absolute inset-0 grid place-items-center bg-black/40" role="progressbar" aria-label="Uploading {content.filename}" aria-valuenow={pct}>
			<div class="w-2/3 max-w-40">
				<div class="h-1.5 overflow-hidden rounded-full bg-white/25"><div class="h-full origin-left rounded-full bg-white transition-transform" style="transform:scaleX({pct / 100})"></div></div>
				<p class="mt-1.5 text-center text-xs font-medium text-white tabular-nums">{pct}%</p>
			</div>
		</div>
	{/if}
{/snippet}

{#if content.kind === 'image' || content.kind === 'sticker'}
	<button
		{@attach fromAction(lazy)}
		class={cell ? 'block size-full bg-raised' : ['relative mt-1 block overflow-hidden rounded-[18px]', { 'bg-raised': content.kind !== 'sticker' }]}
		style={cell ? undefined : `width:${box.w}px;aspect-ratio:${box.w}/${box.h};max-width:100%`}
		onclick={() => failed ? attempt++ : open()}
		aria-label="{failed ? 'Retry' : 'Open'} {content.filename}"
	>
		{#if src}
			<img {src} alt={content.caption ?? content.filename} class="{src === cached ? '' : 'animate-fade'} size-full {cell ? 'object-cover' : 'object-contain'}" draggable="false" decoding="async" />
		{:else if failed}
			<span class="flex size-full items-center justify-center gap-2 text-sm text-subtle"><span class="icon-[lucide--refresh-cw] size-4"></span>Retry image</span>
		{:else}
			<span class="block size-full animate-pulse bg-hover"></span>
		{/if}
		{@render uploading()}
	</button>
{:else if content.kind === 'video'}
	<div {@attach fromAction(lazy)} class={cell ? 'relative size-full bg-black' : 'relative mt-1 overflow-hidden rounded-[18px] bg-black'} style={cell ? undefined : `width:${box.w}px;aspect-ratio:${box.w}/${box.h};max-width:100%`}>
		{#if playing}
			<!-- svelte-ignore a11y_media_has_caption -->
			<video src={playing} poster={src} controls {@attach startPlayback} class="size-full" playsinline onerror={playbackFailed}></video>
		{:else if playbackError}
			<div class="grid size-full place-items-center text-white">{@render recovery()}</div>
		{:else}
			{#if src}<img {src} alt="" class="size-full object-cover opacity-80" />{/if}
			{#if pct === undefined}
				<button class="absolute inset-0 grid place-items-center" onclick={play} aria-label="Play video">
					<span class="grid size-14 place-items-center rounded-full bg-black/55 text-white backdrop-blur transition-transform hover:scale-105">
						{#if loadingFull}<span class="icon-[lucide--loader-circle] size-6 animate-spin"></span>{:else}<span class="icon-[lucide--play] ml-0.5 size-6"></span>{/if}
					</span>
				</button>
			{/if}
			{#if m.durationMs}<span class="absolute right-2 bottom-2 rounded bg-black/60 px-1.5 text-xs text-white tabular-nums">{duration(m.durationMs)}</span>{/if}
		{/if}
		{@render uploading()}
	</div>
{:else if content.kind === 'audio' || content.kind === 'voice'}
	<div class="mt-1.5 flex h-14 w-full max-w-[360px] items-center gap-3 rounded-full border border-line pr-4 pl-2.5">
		{#if playing}
			<audio src={playing} controls {@attach startPlayback} class="h-9 w-full" onerror={playbackFailed}></audio>
		{:else if playbackError}
			{@render recovery()}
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
			<p class="mt-0.5 text-xs text-subtle tabular-nums">{bytes(m.size)}{pct !== undefined ? ` · ${pct}%` : ''}</p>
		</div>
		<button class="icon-btn" aria-label="Download" onclick={() => download(m.source, content.filename, m.mimetype)}>
			<span class="icon-[lucide--download] size-4"></span>
		</button>
	</div>
{/if}
