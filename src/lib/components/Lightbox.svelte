<script lang="ts" module>
	export const lightbox = $state<{
		open?: { source: string; mimetype?: string; filename: string; preview?: string; width?: number; height?: number; from?: { id: string; name: string; avatar?: string; ts?: number } };
	}>({});
</script>

<script lang="ts">
	import { vanish } from '#lib/client/motion.ts';
	import { download } from '#lib/client/media.ts';
	import { loadPicture, type LoadedPicture } from '#lib/client/picture.ts';
	import { fullTime, stamp } from '#lib/client/format.ts';
	import Avatar from './Avatar.svelte';

	let full = $state<string>();
	let failed = $state(false);

	$effect(() => {
		const o = lightbox.open;
		resetView();
		full = undefined;
		failed = false;
		if (!o) return;
		let live = true;
		let picture: LoadedPicture | undefined;
		loadPicture({ source: o.source, opts: { mimetype: o.mimetype } }).then(
			(loaded) => {
				if (!live) loaded.release();
				else {
					picture = loaded;
					full = loaded.url;
				}
			},
			() => live && (failed = true)
		);
		return () => {
			live = false;
			picture?.release();
		};
	});

	const close = () => { lightbox.open = undefined; };

	type Point = { x: number; y: number };
	type Pan = { kind: 'pan'; start: Point; origin: Point; tap?: number };
	type Pinch = { kind: 'pinch'; start: Point; origin: Point; distance: number; scale: number };
	let zoom = $state(1);
	let pan = $state({ x: 0, y: 0 });
	let drag = $state(0);
	let moving = $state(false);
	let gesture: Pinch | Pan | undefined;
	let lastTap: (Point & { time: number }) | undefined;
	let width = $state(0);
	let height = $state(0);
	const dist = (t: TouchList) => Math.hypot(t[0].clientX - t[1].clientX, t[0].clientY - t[1].clientY);
	const midpoint = (t: TouchList) => ({ x: (t[0].clientX + t[1].clientX) / 2, y: (t[0].clientY + t[1].clientY) / 2 });

	function resetView() {
		clearTimeout(settle);
		moving = false;
		grab = gesture = lastTap = undefined;
		zoom = 1;
		pan = { x: 0, y: 0 };
		drag = 0;
	}

	// Measure the untransformed image on resize, never in the move handler.
	function constrain(x: number, y: number) {
		const limit = (n: number, size: number) => {
			const max = Math.max(0, size * (zoom - 1) / 2);
			return Math.max(-max, Math.min(max, n));
		};
		return { x: limit(x, width), y: limit(y, height) };
	}

	// Hold the point under the fingers, including when both move together.
	function scaleAt(z: number, base: number, origin: Point, start: Point, at: Point) {
		zoom = Math.min(5, Math.max(1, z));
		const k = zoom / base;
		pan = constrain(
			(origin.x - (start.x - innerWidth / 2)) * k + at.x - innerWidth / 2,
			(origin.y - (start.y - innerHeight / 2)) * k + at.y - innerHeight / 2
		);
	}
	function zoomAt(z: number, x: number, y: number) {
		scaleAt(z, zoom, pan, { x, y }, { x, y });
	}

	function begin(touches: TouchList, tap?: number) {
		moving = true;
		drag = 0;
		if (!tap) lastTap = undefined;
		if (touches.length === 2) {
			gesture = { kind: 'pinch', start: midpoint(touches), origin: pan, distance: Math.max(1, dist(touches)), scale: zoom };
		} else if (touches.length === 1) {
			const { clientX: x, clientY: y } = touches[0];
			gesture = { kind: 'pan', start: { x, y }, origin: pan, tap };
		} else gesture = undefined;
	}
	function ontouchstart(e: TouchEvent) {
		if ((e.target as Element).closest('button')) return;
		clearTimeout(settle);
		begin(e.touches, e.touches.length === 1 ? e.timeStamp : undefined);
	}
	function ontouchmove(e: TouchEvent) {
		if (!gesture) return;
		if (gesture.kind === 'pinch' && e.touches.length === 2) {
			const g = gesture;
			scaleAt(g.scale * dist(e.touches) / g.distance, g.scale, g.origin, g.start, midpoint(e.touches));
		} else if (gesture.kind === 'pan' && e.touches.length === 1) {
			const dx = e.touches[0].clientX - gesture.start.x;
			const dy = e.touches[0].clientY - gesture.start.y;
			if (Math.hypot(dx, dy) > 8) gesture.tap = undefined;
			if (zoom > 1.01) pan = constrain(gesture.origin.x + dx, gesture.origin.y + dy);
			else drag = dy;
		}
	}
	function ontouchcancel() {
		moving = false;
		gesture = lastTap = undefined;
		drag = 0;
	}
	function ontouchend(e: TouchEvent) {
		// A remaining finger may pan, but lifting it cannot complete a tap.
		if (e.touches.length) return begin(e.touches);
		const g = gesture;
		gesture = undefined;
		moving = false;
		if (Math.abs(drag) > 110) return close();
		drag = 0;
		const t = e.changedTouches[0];
		if (g?.kind !== 'pan' || g.tap === undefined || e.timeStamp - g.tap > 300 || !t ||
			Math.hypot(t.clientX - g.start.x, t.clientY - g.start.y) > 8) {
			lastTap = undefined;
			return;
		}
		if (lastTap && e.timeStamp - lastTap.time < 300 && Math.hypot(t.clientX - lastTap.x, t.clientY - lastTap.y) < 32) {
			lastTap = undefined;
			if (e.cancelable) e.preventDefault();
			zoomAt(zoom > 1.01 ? 1 : 2.5, t.clientX, t.clientY);
		} else lastTap = { x: t.clientX, y: t.clientY, time: e.timeStamp };
	}

	function onwheel(e: WheelEvent) {
		if (!e.ctrlKey && !e.metaKey) return;
		e.preventDefault();
		moving = true;
		zoomAt(zoom * Math.exp(-e.deltaY / 200), e.clientX, e.clientY);
		clearTimeout(settle);
		settle = setTimeout(() => (moving = false), 120);
	}
	let settle: ReturnType<typeof setTimeout> | undefined;
	let grab = $state<{ x: number; y: number; p: { x: number; y: number } }>();
	function onpointerdown(e: PointerEvent) {
		if (e.pointerType !== 'mouse' || zoom <= 1.01) return;
		e.preventDefault();
		grab = { x: e.clientX, y: e.clientY, p: { ...pan } };
		moving = true;
		(e.currentTarget as HTMLElement).setPointerCapture(e.pointerId);
	}
	function onpointermove(e: PointerEvent) {
		if (grab) pan = constrain(grab.p.x + e.clientX - grab.x, grab.p.y + e.clientY - grab.y);
	}
	function onpointerup() {
		if (!grab) return;
		grab = undefined;
		moving = false;
	}

	// Consume viewer keys before the focused composer or the room's Escape
	// shortcut can clear a reply, dismiss a thread, or mark history read.
	function viewerKey(e: KeyboardEvent) {
		if (!lightbox.open || e.metaKey || e.ctrlKey || e.altKey) return;
		if (e.key === 'Escape') close();
		else if (e.key === '+' || e.key === '=') zoomAt(zoom * 1.25, innerWidth / 2, innerHeight / 2);
		else if (e.key === '-') zoomAt(zoom / 1.25, innerWidth / 2, innerHeight / 2);
		else if (e.key === '0') {
			zoom = 1;
			pan = { x: 0, y: 0 };
		} else return;
		e.preventDefault();
		e.stopImmediatePropagation();
		if (zoom === 1) pan = { x: 0, y: 0 };
	}
	$effect(() => {
		if (!lightbox.open) return;
		window.addEventListener('keydown', viewerKey, true);
		return () => window.removeEventListener('keydown', viewerKey, true);
	});
</script>

{#if lightbox.open}
	{const o = $derived(lightbox.open)}
	<!-- svelte-ignore a11y_click_events_have_key_events, a11y_no_static_element_interactions -->
	<div
		out:vanish={{ scale: 1, duration: 180 }}
		class="animate-fade fixed inset-0 z-50 flex touch-none flex-col backdrop-blur-sm"
		style="background:rgb(0 0 0 / {0.95 * Math.max(0.2, 1 - Math.abs(drag) / 400)})"
		onclick={() => zoom <= 1.01 && close()}
		{ontouchstart}
		{ontouchmove}
		{ontouchend}
		{ontouchcancel}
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
		<div class="relative grid min-h-0 flex-1 place-items-center p-4 pt-0" {onwheel}>
			<!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
			<img
				bind:clientWidth={width}
				bind:clientHeight={height}
				src={full ?? o.preview}
				alt={o.filename}
				class="animate-pop max-h-[calc(100dvh-72px)] max-w-[calc(100vw-32px)] rounded object-contain select-none {full || failed ? '' : 'blur-sm'} {moving ? '' : 'transition-transform duration-300 ease-[cubic-bezier(0.32,0.72,0,1)]'} {zoom > 1.01 ? (grab ? 'cursor-grabbing' : 'cursor-grab') : 'cursor-zoom-in'}"
				style="{o.width && o.height ? `aspect-ratio:${o.width}/${o.height};` : ''}transform:translate3d({pan.x}px,{pan.y + drag}px,0) scale({zoom})"
				draggable="false"
				onclick={(e) => e.stopPropagation()}
				ondblclick={(e) => zoomAt(zoom > 1.01 ? 1 : 2.5, e.clientX, e.clientY)}
				{onpointerdown}
				{onpointermove}
				{onpointerup}
				onpointercancel={onpointerup}
			/>
			{#if failed}
				<p class="absolute bottom-6 left-1/2 flex -translate-x-1/2 items-center gap-2 rounded-full bg-black/60 px-4 py-2 text-sm text-white"><span class="icon-[lucide--image-off] size-4"></span>Couldn’t load the full picture</p>
			{:else if !full}
				<span class="icon-[lucide--loader-circle] absolute size-6 animate-spin text-white/70"></span>
			{/if}
		</div>
	</div>
{/if}
