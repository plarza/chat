<script lang="ts">
	import { paneOut } from '#lib/client/motion.ts';
	import Empty from './Empty.svelte';
	import { slideAway, swipeBack } from '#lib/client/gestures.ts';
	import { narrow } from '#lib/client/device.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { stamp } from '#lib/client/format.ts';
	import { rooms, shortName, ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import { people } from '#lib/client/people.svelte.ts';
	import PaneHeader from './PaneHeader.svelte';
	import MxcImage from './MxcImage.svelte';
	import { pieces } from '#lib/client/snippet.ts';
	import { whenNear } from '#lib/client/near.ts';

	let { roomId }: { roomId: string } = $props();

	interface Hit {
		roomId: string;
		eventId: string;
		senderId: string;
		senderName?: string;
		senderAvatar?: string;
		ts: number;
		body: string;
		emotes?: Record<string, string>;
	}

	let term = $state('');
	let scope = $state<'room' | 'all'>('room');
	let hits = $state.raw<Hit[]>([]);
	/** Older ones may come: the last page had some (the engine answers none only at the end). */
	let more = $state(false);
	let loading = $state(false);
	let error = $state<string>();
	let searched = $state('');
	const PAGE = 100;

	/** The search being answered: an older one's answer is dropped. */
	let asked = 0;

	/** This device's index: every chat's whole history, encrypted ones too. Newest first. */
	async function search(older = false) {
		const q = term.trim();
		if (!q || (older && loading)) return;
		const n = ++asked;
		loading = true;
		error = undefined;
		if (!older) more = false;
		try {
			const before = older ? hits.at(-1)?.ts : undefined;
			const page = (await sdk.searchMessages({ term: q, roomId: scope === 'room' ? roomId : undefined, before, limit: PAGE })).map((h) => ({ ...h, body: h.text }));
			if (n !== asked) return;
			hits = older ? [...hits, ...page] : page;
			more = page.length > 0;
			searched = q;
		} catch (e) {
			if (n === asked) error = (e as Error).message;
		} finally {
			if (n === asked) loading = false;
		}
	}

	// Results come as you type, once you pause: no need to press Return (it still searches at once).
	let typingTimer: ReturnType<typeof setTimeout> | undefined;
	function oninput() {
		clearTimeout(typingTimer);
		const q = term.trim();
		if (q.length < 2 || q === searched) return;
		typingTimer = setTimeout(() => void search(), 450);
	}
	$effect(() => () => clearTimeout(typingTimer));

	let paneEl = $state<HTMLElement>();
	// Opening search puts the cursor in it, after the click that opened it has settled.
	const focusOnOpen = (el: HTMLInputElement) => {
		el.focus({ preventScroll: true });
		requestAnimationFrame(() => document.activeElement !== el && el.focus({ preventScroll: true }));
	};
	const closePane = () => (ui.search = false);
</script>

<aside bind:this={paneEl} use:swipeBack={{ enabled: narrow, onback: closePane }} out:paneOut class="pane animate-fade flex w-full max-w-[420px] shrink-0 flex-col border-l border-line bg-main max-lg:fixed max-lg:inset-y-0 max-lg:right-0 max-lg:z-30 max-lg:shadow-2xl" aria-label="Search">
	<PaneHeader title="Search" onback={() => slideAway(paneEl, closePane)} />
	<form class="space-y-[10px] px-[12px] pt-1 pb-3 max-md:pt-3" onsubmit={(e) => (e.preventDefault(), clearTimeout(typingTimer), search())}>
		<label class="flex h-[40px] items-center gap-2 rounded-full bg-sunken pr-3 pl-3.5 text-subtle transition-colors focus-within:text-fg">
			<span class="icon-[lucide--search] size-4 shrink-0"></span>
			<input class="min-w-0 flex-1 bg-transparent text-[14.5px] text-fg outline-none placeholder:text-subtle" placeholder="Search messages" bind:value={term} {oninput} use:focusOnOpen enterkeyhint="search" />
		</label>
		<!-- Where to look: the same pills as the settings sections. -->
		<div class="flex gap-[6px]">
			{#each [['room', 'This room'], ['all', 'All rooms']] as const as [id, label] (id)}
				<button type="button" class="h-[34px] rounded-full px-3.5 text-[13.5px] font-medium transition-colors {scope === id ? 'bg-fg text-main' : 'bg-sunken text-muted hover:text-fg'}" aria-pressed={scope === id} onclick={() => { if (scope === id) return; scope = id; if (term.trim()) void search(); }}>{label}</button>
			{/each}
		</div>
	</form>

	<div class="scroll flex-1 px-[12px] pb-4">
		{#if loading && !hits.length}
			<div class="flex justify-center py-16 text-subtle"><span class="icon-[lucide--loader-circle] size-5 animate-spin"></span></div>
		{:else if error}
			<Empty icon="icon-[lucide--circle-alert]" title="Search didn’t work" hint={error} />
		{:else if searched && !hits.length}
			<Empty icon="icon-[lucide--search-x]" title="No results">
				{#if scope === 'room'}<button class="btn-soft h-8 px-3.5 text-[13px]" onclick={() => ((scope = 'all'), void search())}>All rooms</button>{/if}
			</Empty>
		{/if}

		{#each hits as h (h.roomId + h.eventId)}
			<button class="flex w-full gap-3 rounded-[20px] px-3 py-2.5 text-left transition-colors hover:bg-hover" onclick={() => ui.jump(h.roomId, h.eventId)}>
				<Avatar mxc={h.senderAvatar ?? people.member(h.roomId, h.senderId)?.avatarUrl} name={h.senderName ?? h.senderId} id={h.senderId} size={32} />
				<span class="min-w-0 flex-1">
					<span class="flex items-baseline gap-2">
						<span class="truncate text-sm font-semibold">{h.senderName ?? people.member(h.roomId, h.senderId)?.displayName ?? shortName(h.senderId)}</span>
						<span class="shrink-0 text-xs text-subtle tabular-nums">{stamp(h.ts)}</span>
					</span>
					{#if scope === 'all'}<span class="block truncate text-xs text-muted">{rooms.get(h.roomId)?.name ?? ''}</span>{/if}
					<span class="mt-0.5 line-clamp-3 text-sm break-words text-fg/90">
						{#each pieces(h.body, searched, h.emotes) as p, i (i)}{#if p.mxc}<MxcImage mxc={p.mxc} size={32} class="inline-block size-[18px] object-contain align-[-4px]" alt={p.text} />{:else if p.hit}<mark class="rounded-sm bg-warning/25 text-fg">{p.text}</mark>{:else}{p.text}{/if}{/each}
					</span>
				</span>
			</button>
		{/each}

		{#if more}
			{#key hits.length}
				<div class="flex justify-center py-4 text-subtle" {@attach (el) => whenNear(el, () => void search(true))}><span class="icon-[lucide--loader-circle] size-5 animate-spin"></span></div>
			{/key}
		{/if}
	</div>
</aside>
