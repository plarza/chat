<script lang="ts">
	import { avatarNow, avatarUrl } from '#lib/client/media.ts';
	import { observeNear, whenNear } from '#lib/client/near.ts';
	import { untrack } from 'svelte';
	import { avatarTint, people } from '#lib/client/people.svelte.ts';

	let {
		mxc,
		name,
		id = name,
		size = 32,
		shape = 'circle',
		class: cls = '',
		presence: given,
		presenceOf,
		ring = 'ring-sidebar'
	}: {
		mxc?: string;
		name: string;
		id?: string;
		size?: number;
		shape?: 'circle' | 'squircle';
		class?: string;
		/** A dot in the corner: green online, amber away. Nothing when offline or unknown. */
		presence?: 'online' | 'unavailable' | 'offline';
		/** Someone whose presence the dot shows, kept fresh while this is on screen. */
		presenceOf?: string;
		/** The ring around the dot: the colour behind the avatar. */
		ring?: string;
	} = $props();
	const dot = $derived(Math.max(8, Math.round(size * 0.3)));
	const presence = $derived(given ?? (presenceOf ? people.presence(presenceOf) : undefined));

	// Already loaded: on the first frame. Otherwise once it's near the screen.
	let src = $state<string | undefined>(untrack(() => (mxc ? avatarNow(mxc, size) : undefined)));
	let failed = $state(false);
	let el = $state<HTMLElement>();
	let near = $state(false);

	$effect(() => {
		if (!el) return;
		if (presenceOf) return observeNear(el, (inRange) => (near = inRange));
		return whenNear(el, () => (near = true));
	});

	$effect(() => (near && presenceOf ? people.watchPresence(presenceOf) : undefined));

	$effect(() => {
		failed = false;
		if (!mxc) return void (src = undefined);
		const now = avatarNow(mxc, size);
		src = now;
		if (now || !near) return;
		let live = true;
		avatarUrl(mxc, size)
			.then((u) => live && (src = u))
			.catch(() => live && (failed = true));
		return () => (live = false);
	});

	const initial = $derived(
		(name.replace(/^[@#!+]/, '').match(/\p{L}|\p{N}|\p{Extended_Pictographic}/u)?.[0] ?? '?').toUpperCase()
	);
</script>

{#snippet face()}
<span
	bind:this={el}
	class="relative inline-flex shrink-0 items-center justify-center overflow-hidden bg-raised font-semibold text-muted select-none {shape === 'circle'
		? 'rounded-full'
		: 'rounded-[30%]'} {cls}"
	style="width:{size}px;height:{size}px;font-size:{Math.round(size * 0.42)}px;{src && !failed ? 'box-shadow:inset 0 0 0 1px var(--color-line)' : `background:${avatarTint(id ?? name, undefined)};color:white;font-weight:700`}"
	aria-hidden="true"
>
	{#if src && !failed}
		<img {src} alt="" class="size-full object-cover" draggable="false" decoding="async" onerror={() => (failed = true)} />
	{:else}
		{initial}
	{/if}
</span>
{/snippet}

{#if presence === 'online' || presence === 'unavailable'}
	<span class="relative inline-flex shrink-0">
		{@render face()}
		<span
			class="absolute -right-px -bottom-px rounded-full ring-2 {ring} {presence === 'online' ? 'bg-success' : 'bg-warning'}"
			style="width:{dot}px;height:{dot}px"
			title={presence === 'online' ? 'Online' : 'Away'}
		></span>
	</span>
{:else}
	{@render face()}
{/if}
