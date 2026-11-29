<script lang="ts" module>
	export const lightbox = $state<{
		open?: { source: string; mimetype?: string; filename: string; preview?: string; width?: number; height?: number; from?: { id: string; name: string; avatar?: string; ts?: number } };
	}>({});
</script>

<script lang="ts">
	import { vanish } from '#lib/client/motion.ts';
	import { download, mediaUrl } from '#lib/client/media.ts';
	import { fullTime, stamp } from '#lib/client/format.ts';
	import Avatar from './Avatar.svelte';

	let full = $state<string>();

	$effect(() => {
		const o = lightbox.open;
		full = undefined;
		if (!o) return;
		let live = true;
		mediaUrl(o.source, { mimetype: o.mimetype }).then((u) => live && (full = u));
		return () => (live = false);
	});

	const close = () => {
		lightbox.open = undefined;
		zoom = 1;
		pan = { x: 0, y: 0 };
		drag = 0;
	};

	// Touch: pinch or double-tap to zoom, drag to look around a zoomed image, and drag an
	// unzoomed one down (or up) to put it away, as in Photos.
	let zoom = $state(1);
	let pan = $state({ x: 0, y: 0 });
	let drag = $state(0);
	let moving = $state(false);
	let gesture: { kind: 'pinch'; d0: number; z0: number } | { kind: 'pan'; x0: number; y0: number; p0: { x: number; y: number } } | undefined;
	let lastTap = 0;
	const dist = (t: TouchList) => Math.hypot(t[0].clientX - t[1].clientX, t[0].clientY - t[1].clientY);

	function ontouchstart(e: TouchEvent) {
		moving = true;
		if (e.touches.length === 2) gesture = { kind: 'pinch', d0: dist(e.touches), z0: zoom };
		else if (e.touches.length === 1) gesture = { kind: 'pan', x0: e.touches[0].clientX, y0: e.touches[0].clientY, p0: { ...pan } };
	}
	function ontouchmove(e: TouchEvent) {
		if (!gesture) return;
		if (gesture.kind === 'pinch' && e.touches.length === 2) {
			zoom = Math.min(5, Math.max(0.7, (gesture.z0 * dist(e.touches)) / gesture.d0));
		} else if (gesture.kind === 'pan' && e.touches.length === 1) {
			const dx = e.touches[0].clientX - gesture.x0;
			const dy = e.touches[0].clientY - gesture.y0;
			if (zoom > 1.01) pan = { x: gesture.p0.x + dx, y: gesture.p0.y + dy };
			else drag = dy;
		}
	}
	function ontouchend(e: TouchEvent) {
		if (e.touches.length) return;
		moving = false;
		gesture = undefined;
		if (Math.abs(drag) > 110) return close();
		drag = 0;
		if (zoom < 1) zoom = 1;
		if (zoom <= 1.01) pan = { x: 0, y: 0 };
		// Double tap: zoom in where tapped, or back out.
		const t = e.changedTouches[0];
		if (e.timeStamp - lastTap < 300 && t) {
			lastTap = 0;
			if (zoom > 1.01) {
				zoom = 1;
				pan = { x: 0, y: 0 };
			} else {
				zoom = 2.5;
				pan = { x: (innerWidth / 2 - t.clientX) * 1.5, y: (innerHeight / 2 - t.clientY) * 1.5 };
			}
		} else lastTap = e.timeStamp;
	}
</script>

<svelte:window
	onkeydown={(e) => {
		if (!lightbox.open || e.metaKey || e.ctrlKey || e.altKey) return;
		if (e.key === 'Escape') close();
		else if (e.key === '+' || e.key === '=') zoom = Math.min(5, zoom * 1.25);
		else if (e.key === '-') zoom = Math.max(1, zoom / 1.25);
		else if (e.key === '0') {
			zoom = 1;
			pan = { x: 0, y: 0 };
		} else return;
		e.preventDefault();
		if (zoom === 1) pan = { x: 0, y: 0 };
	}}
/>

{#if lightbox.open}
	{@const o = lightbox.open}
	<!-- svelte-ignore a11y_click_events_have_key_events, a11y_no_static_element_interactions -->
	<div
		out:vanish={{ scale: 1, duration: 180 }}
		class="animate-fade fixed inset-0 z-50 flex touch-none flex-col backdrop-blur-sm"
		style="background:rgb(0 0 0 / {0.95 * Math.max(0.2, 1 - Math.abs(drag) / 400)})"
		onclick={() => zoom <= 1.01 && close()}
		{ontouchstart}
		{ontouchmove}
		{ontouchend}
		ontouchcancel={ontouchend}
	>
		<header class="box-content flex h-14 shrink-0 items-center gap-2.5 pr-3 pl-4 pt-[env(safe-area-inset-top)] text-white transition-opacity {drag || zoom > 1.01 ? 'opacity-0' : ''}">
			{#if o.from}
				<Avatar mxc={o.from.avatar} name={o.from.name} id={o.from.id} size={32} />
				<div class="min-w-0 flex-1 leading-tight">
					<p class="truncate text-sm font-medium">{o.from.name}</p>
					<p class="truncate text-xs text-white/60 tabular-nums">{#if o.from.ts}<time title={fullTime(o.from.ts)}>{stamp(o.from.ts)}</time>{/if}{#if o.from.ts && o.filename}{' · '}{/if}{o.filename}</p>
				</div>
			{:else}
				<p class="min-w-0 flex-1 truncate text-sm font-medium">{o.filename}</p>
			{/if}
			<button class="icon-btn rounded-full text-white/80 hover:bg-white/10 hover:text-white" aria-label="Download" title="Download" onclick={(e) => (e.stopPropagation(), download(o.source, o.filename, o.mimetype))}>
				<span class="icon-[lucide--download] size-5"></span>
			</button>
			<button class="icon-btn rounded-full text-white/80 hover:bg-white/10 hover:text-white" aria-label="Close" title="Close" onclick={close}><span class="icon-[lucide--x] size-5"></span></button>
		</header>
		<div class="grid min-h-0 flex-1 place-items-center p-4 pt-0">
			<!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
			<img
				src={full ?? o.preview}
				alt={o.filename}
				class="animate-pop max-h-[calc(100dvh-72px)] max-w-[calc(100vw-32px)] rounded object-contain {full ? '' : 'blur-sm'} {moving ? '' : 'transition-transform duration-300 ease-[cubic-bezier(0.32,0.72,0,1)]'}"
				style="{o.width && o.height ? `aspect-ratio:${o.width}/${o.height};` : ''}transform:translate3d({pan.x}px,{pan.y + drag}px,0) scale({zoom})"
				onclick={(e) => e.stopPropagation()}
			/>
		</div>
	</div>
{/if}
