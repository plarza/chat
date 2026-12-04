<script lang="ts">
	import { paneOut } from '#lib/client/motion.ts';
	import Empty from './Empty.svelte';
	import { slideAway, swipeBack } from '#lib/client/gestures.ts';
	import { narrow } from '#lib/client/device.ts';
	import type { TEvent } from '#lib/protocol.ts';
	import { sdk, subscribe } from '#lib/client/bridge.ts';
	import { api } from '#lib/client/api.ts';
	import { stamp } from '#lib/client/format.ts';
	import { rooms, shortName, ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import { people } from '#lib/client/people.svelte.ts';
	import PaneHeader from './PaneHeader.svelte';
	import MxcImage from './MxcImage.svelte';
	import { emotesIn, pieces } from '#lib/client/snippet.ts';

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

	const room = $derived(rooms.get(roomId));
	let term = $state('');
	let scope = $state<'room' | 'all'>('room');
	let hits = $state.raw<Hit[]>([]);
	let next = $state<string>();
	let loading = $state(false);
	let error = $state<string>();
	/** For on-device search: how much history was looked through. */
	let scanned = $state<{ count: number; complete: boolean }>();
	let searched = $state('');
	/** The on-device search in progress, if any. */
	let running = $state<string>();
	let cancelRun: (() => void) | undefined;
	function stop() {
		cancelRun?.();
		cancelRun = undefined;
		running = undefined;
	}
	$effect(() => () => stop());

	const local = $derived(scope === 'room' && !!room?.isEncrypted);

	function fromEvent(e: TEvent): Hit {
		const c = e.content;
		const body = c.type === 'text' ? c.body : c.type === 'media' ? (c.caption ?? c.filename) : c.type === 'poll' ? c.question : '';
		return { roomId, eventId: e.eventId!, senderId: e.senderId, senderName: e.senderName, senderAvatar: e.senderAvatar, ts: e.ts, body, emotes: emotesIn(c.type === 'text' ? c.html : undefined) };
	}

	/** Hits from each source, newest first, each message once. */
	function merge(...lists: Hit[][]): Hit[] {
		const seen = new Map<string, Hit>();
		for (const list of lists) for (const h of list) if (!seen.has(h.eventId)) seen.set(h.eventId, h);
		return [...seen.values()].sort((a, b) => b.ts - a.ts);
	}

	async function search(more = false) {
		const q = term.trim();
		if (!q) return;
		loading = true;
		error = undefined;
		if (!more) {
			stop();
			hits = [];
			scanned = undefined;
			next = undefined;
		}
		try {
			// This device's own index first, at once: every chat it has read, encrypted ones too.
			let indexed: Hit[] = [];
			if (!more) {
				indexed = (await sdk.searchMessages({ term: q, roomId: scope === 'room' ? roomId : undefined })).map((h) => ({ ...h, body: h.text }));
				if (term.trim() !== q) return;
				hits = indexed;
				searched = q;
			}
			if (local) {
				// Then the rest of an encrypted room's history, read page by page.
				const id = crypto.randomUUID();
				running = id;
				scanned = { count: 0, complete: false };
				const unsub = subscribe(`search:${id}`, (r) => {
					if (running !== id) return;
					hits = merge(indexed, r.results.map(fromEvent));
					scanned = { count: r.scanned, complete: r.complete };
					if (r.done) running = undefined;
				});
				cancelRun = () => {
					unsub();
					sdk.cancelSearch(id).catch(() => {});
				};
				await sdk.searchRoom({ id, roomId, term: q });
				unsub();
				if (running === id) running = undefined;
			} else {
				// And the server's, for the chats it can read: their whole history.
				const res = await api.post(`/_matrix/client/v3/search${more && next ? `?next_batch=${encodeURIComponent(next)}` : ''}`, {
					search_categories: {
						room_events: {
							search_term: q,
							keys: ['content.body'],
							order_by: 'recent',
							filter: scope === 'room' ? { rooms: [roomId] } : undefined,
							event_context: { before_limit: 0, after_limit: 0, include_profile: true }
						}
					}
				});
				const r = res.search_categories.room_events;
				const page: Hit[] = (r.results ?? []).map((x: any) => ({
					roomId: x.result.room_id,
					eventId: x.result.event_id,
					senderId: x.result.sender,
					senderName: x.context?.profile_info?.[x.result.sender]?.displayname ?? people.member(x.result.room_id, x.result.sender)?.displayName,
					senderAvatar: x.context?.profile_info?.[x.result.sender]?.avatar_url,
					ts: x.result.origin_server_ts,
					body: x.result.content?.body ?? '',
					emotes: emotesIn(x.result.content?.formatted_body)
				}));
				hits = merge(hits, page);
				next = r.next_batch;
			}
			searched = q;
		} catch (e) {
			// The index answered: a server that couldn't search as well isn't worth an error.
			if (!hits.length) error = (e as Error).message;
		} finally {
			loading = false;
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
				<button type="button" class="h-[34px] rounded-full px-3.5 text-[13.5px] font-medium transition-colors {scope === id ? 'bg-fg text-main' : 'bg-sunken text-muted hover:text-fg'}" aria-pressed={scope === id} onclick={() => { if (scope === id) return; stop(); scope = id; if (term.trim()) void search(); }}>{label}</button>
			{/each}
		</div>
	</form>

	<div class="scroll flex-1 px-[12px] pb-4">
		{#if running && scanned}
			<!-- On-device search walks the room's history page by page: show how far it's got. -->
			<div class="mb-2 rounded-[20px] bg-sunken px-4 py-3">
				<div class="flex items-center justify-between gap-3 text-xs text-muted">
					<span class="tabular-nums">{scanned.count.toLocaleString()}</span>
					<button class="font-medium text-fg hover:underline" onclick={stop}>Stop</button>
				</div>
				<div class="mt-2 h-1 overflow-hidden rounded-full bg-hover"><div class="h-full w-1/3 animate-[slide_1.1s_ease-in-out_infinite] rounded-full bg-accent"></div></div>
			</div>
		{:else if loading && !hits.length}
			<div class="flex justify-center py-16 text-subtle"><span class="icon-[lucide--loader-circle] size-5 animate-spin"></span></div>
		{:else if error}
			<Empty icon="icon-[lucide--circle-alert]" title="Search didn’t work" hint={error} />
		{:else if searched && !hits.length && !running}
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

		{#if next && !local}
			<button class="btn-soft mt-2 w-full" disabled={loading} onclick={() => search(true)}>More</button>
		{/if}
	</div>
</aside>
