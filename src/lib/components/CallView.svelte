<script lang="ts">
	import { fromAction } from 'svelte/attachments';
	import { sdk, subscribe } from '#lib/client/bridge.ts';
	import { untrack } from 'svelte';
	import { rooms, ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import { tip } from '#lib/client/tooltip.ts';

	let { roomId, voiceOnly = false }: { roomId: string; voiceOnly?: boolean } = $props();

	let iframe = $state<HTMLIFrameElement>();
	let url = $state<string>();
	let callId = $state<string>();
	let error = $state<string>();
	let expanded = $state(false);
	/** Bumped by "Try again": the call starts over. */
	let attempt = $state(0);
	const room = $derived(rooms.get(roomId));
	// Read once per attempt: whether this is a call already going in the room.
	let joining = $state(false);
	let since = $state<number>();
	let now = $state(Date.now());
	$effect(() => {
		if (!since) return;
		const t = setInterval(() => (now = Date.now()), 1000);
		return () => clearInterval(t);
	});
	const elapsed = $derived.by(() => {
		if (!since) return '';
		const s = Math.max(0, Math.floor((now - since) / 1000));
		const h = Math.floor(s / 3600);
		const mm = String(Math.floor((s % 3600) / 60)).padStart(h ? 2 : 1, '0');
		return `${h ? h + ':' : ''}${mm}:${String(s % 60).padStart(2, '0')}`;
	});

	function end() {
		if (callId) void sdk.endCall(callId);
		ui.callRoom = undefined;
	}

	$effect(() => {
		void attempt;
		let live = true;
		let unsubscribe: (() => void) | undefined;
		error = undefined;
		url = undefined;
		since = undefined;
		joining = !!untrack(() => rooms.get(roomId)?.call.active);
		const dark = !matchMedia('(prefers-color-scheme: light)').matches || document.documentElement.dataset.theme === 'dark';
		sdk
			.startCall({
				roomId,
				elementCallUrl: new URL('/element-call/index.html', location.origin).href,
				parentUrl: location.href,
				intent: joining ? 'join' : 'start',
				voiceOnly,
				theme: dark ? 'dark' : 'light',
				language: navigator.language
			})
			.then((r) => {
				if (!live) return void sdk.endCall(r.callId);
				callId = r.callId;
				// Driver -> widget.
				unsubscribe = subscribe(`call:${r.callId}`, (ev) => {
					if (ev.kind === 'ended') return end();
					try {
						if (import.meta.env.DEV) console.debug('[call] → widget', ev.message.slice(0, 160));
						iframe?.contentWindow?.postMessage(JSON.parse(ev.message), location.origin);
					} catch (e) {
						console.warn('[call] bad message from driver', e);
					}
				});
				url = r.url;
				since = Date.now();
			})
			.catch((e) => {
				if (live) error = (e as Error)?.message || String(e);
			});
		return () => {
			live = false;
			unsubscribe?.();
			if (callId) void sdk.endCall(callId);
			callId = undefined;
		};
	});

	// Widget -> driver.
	function onmessage(e: MessageEvent) {
		if (!iframe || e.source !== iframe.contentWindow || e.origin !== location.origin || !callId) return;
		const data = e.data as { api?: string; action?: string };
		if (import.meta.env.DEV) console.debug('[call] ← widget', JSON.stringify(data).slice(0, 160));
		// Requests from the widget (fromWidget) and its replies to ours (toWidget) both go to the driver.
		if (data?.api !== 'fromWidget' && data?.api !== 'toWidget') return;
		void sdk.callMessage({ callId, message: JSON.stringify(data) });
		if (data.api === 'fromWidget' && (data.action === 'im.vector.hangup' || data.action === 'io.element.close')) end();
	}
</script>

<svelte:window {onmessage} />

<!--
	The call: a stage over the top of the room, its controls in a floating pill beneath it (never over
	Element Call's own buttons, or under the room's buttons or an open pane).
-->
<div
	class="call relative flex shrink-0 flex-col gap-2 px-2 pt-2 transition-[height] duration-200 ease-out motion-reduce:transition-none md:px-3 md:pt-[60px] {expanded ? 'h-[calc(100%-var(--comp-h,48px)-var(--head-h,0px))]' : 'h-[min(62%,600px)]'}"
	style="padding-right: calc(var(--pane-w, 0px) + var(--call-gutter))"
>
	<div class="stage relative min-h-0 flex-1 overflow-hidden rounded-2xl bg-sunken/50">
		{#if error}
			<div class="animate-fade grid h-full place-items-center overflow-y-auto p-6 text-center">
				<div class="flex flex-col items-center">
					<span class="grid size-12 place-items-center rounded-full bg-danger/12 text-danger"><span class="icon-[lucide--phone-off] size-5"></span></span>
					<p class="mt-3.5 text-[15px] font-medium text-fg">Couldn’t connect the call</p>
					<p class="mt-1 line-clamp-2 max-w-[320px] text-[13px] leading-snug break-words text-subtle" title={error}>{error}</p>
					<div class="mt-4 flex gap-2">
						<button class="btn-soft" onclick={end}>Close</button>
						<button class="btn-primary" onclick={() => attempt++}><span class="icon-[lucide--rotate-cw] size-4"></span>Try again</button>
					</div>
				</div>
			</div>
		{:else if url}
			<iframe
				bind:this={iframe}
				src={url}
				title="Call"
				class="size-full border-0"
				allow="camera; microphone; display-capture; autoplay; clipboard-write; screen-wake-lock"
			></iframe>
		{:else}
			<div class="grid h-full place-items-center p-6 text-center" role="status">
				<div class="flex flex-col items-center">
					<span class="ring-pulse relative grid rounded-full">
						<Avatar mxc={room?.avatarUrl} name={room?.name ?? roomId} id={roomId} size={64} ring="ring-rail" />
					</span>
					<p class="mt-4 text-[15px] font-medium text-fg">{joining ? 'Joining call…' : 'Starting call…'}</p>
					{#if room?.name}<p class="mt-0.5 max-w-[280px] truncate text-[13px] text-subtle">{room.name}</p>{/if}
				</div>
			</div>
		{/if}
	</div>
	{#if !error}
		<div class="flex h-12 shrink-0 items-start justify-center pb-2 max-md:h-14">
			<div class="call-bar flex h-10 items-center gap-1 rounded-full p-1 pl-3.5 max-md:h-12 max-md:pl-4">
				<span class="flex items-center gap-2 pr-2 text-[13px] text-muted">
					<span class="size-2 rounded-full {url ? 'bg-success' : 'animate-pulse bg-subtle'}"></span>
					<span>{voiceOnly ? 'Voice call' : 'Video call'}</span>
					{#if elapsed}<span class="font-mono text-[12px] text-subtle tabular-nums">{elapsed}</span>{/if}
				</span>
				<button class="icon-btn size-8 rounded-full max-md:size-10" {@attach fromAction(tip, () => ({ text: expanded ? 'Shrink' : 'Expand', side: 'bottom' as const }))} aria-label={expanded ? 'Shrink call' : 'Expand call'} onclick={() => (expanded = !expanded)}>
					<span class="{expanded ? 'icon-[lucide--minimize-2]' : 'icon-[lucide--maximize-2]'} size-4"></span>
				</button>
				<button class="inline-flex h-8 items-center gap-1.5 rounded-full bg-danger px-3.5 max-md:h-10 max-md:px-4 text-[13px] font-medium text-white transition-[filter] duration-100 hover:brightness-110" onclick={end}>
					<span class="icon-[lucide--phone-off] size-4"></span>Leave
				</button>
			</div>
		</div>
	{/if}
</div>

<style>
	.call {
		--call-gutter: 8px;
	}
	@media (min-width: 768px) {
		.call {
			--call-gutter: 12px;
		}
	}
	.call-bar {
		background: var(--color-material);
		backdrop-filter: blur(28px) saturate(1.8);
		box-shadow: var(--shadow-float);
	}
	@media (prefers-reduced-motion: no-preference) {
		.ring-pulse::before,
		.ring-pulse::after {
			content: '';
			position: absolute;
			inset: 0;
			border-radius: 999px;
			box-shadow: 0 0 0 2px var(--color-accent);
			opacity: 0;
			animation: ring 2.4s cubic-bezier(0.2, 0.8, 0.2, 1) infinite;
		}
		.ring-pulse::after {
			animation-delay: 1.2s;
		}
	}
	@keyframes ring {
		0% {
			opacity: 0.55;
			transform: scale(1);
		}
		100% {
			opacity: 0;
			transform: scale(1.6);
		}
	}
</style>
