<script lang="ts">
	import { avatarUrl } from '#lib/client/media.ts';

	let {
		mxc,
		name,
		id = name,
		size = 32,
		shape = 'circle',
		class: cls = ''
	}: { mxc?: string; name: string; id?: string; size?: number; shape?: 'circle' | 'squircle'; class?: string } = $props();

	let src = $state<string | undefined>();
	let failed = $state(false);

	$effect(() => {
		src = undefined;
		failed = false;
		if (!mxc) return;
		let live = true;
		avatarUrl(mxc, size)
			.then((u) => live && (src = u))
			.catch(() => live && (failed = true));
		return () => (live = false);
	});

	// A stable hue per id, so a person keeps their colour everywhere.
	const hue = $derived.by(() => {
		let h = 0;
		for (const c of id) h = (h * 31 + c.charCodeAt(0)) >>> 0;
		return h % 360;
	});
	const initial = $derived(
		(name.replace(/^[@#!+]/, '').match(/\p{L}|\p{N}|\p{Extended_Pictographic}/u)?.[0] ?? '?').toUpperCase()
	);
</script>

<span
	class="relative inline-flex shrink-0 items-center justify-center overflow-hidden font-semibold text-white select-none {shape === 'circle'
		? 'rounded-full'
		: 'rounded-[30%]'} {cls}"
	style="width:{size}px;height:{size}px;font-size:{Math.round(size * 0.42)}px;background:oklch(0.55 0.13 {hue})"
	aria-hidden="true"
>
	{#if src && !failed}
		<img {src} alt="" class="size-full object-cover" draggable="false" decoding="async" onerror={() => (failed = true)} />
	{:else}
		{initial}
	{/if}
</span>
