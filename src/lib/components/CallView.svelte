<script lang="ts">
	import { sdk, subscribe } from '#lib/client/bridge.ts';
	import { rooms, ui } from '#lib/client/state.svelte.ts';

	let { roomId, voiceOnly = false }: { roomId: string; voiceOnly?: boolean } = $props();

	let iframe = $state<HTMLIFrameElement>();
	let url = $state<string>();
	let callId = $state<string>();
	let error = $state<string>();
	let expanded = $state(false);

	function end() {
		if (callId) void sdk.endCall(callId);
		ui.callRoom = undefined;
	}

	$effect(() => {
		let live = true;
		let unsubscribe: (() => void) | undefined;
		const dark = !matchMedia('(prefers-color-scheme: light)').matches || document.documentElement.dataset.theme === 'dark';
		sdk
			.startCall({
				roomId,
				elementCallUrl: new URL('/element-call/index.html', location.origin).href,
				parentUrl: location.href,
				intent: rooms.get(roomId)?.call.active ? 'join' : 'start',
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
			})
			.catch((e) => (error = (e as Error).message));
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

<div class="relative shrink-0 border-b border-line bg-rail transition-[height] duration-200 {expanded ? 'h-[calc(100%-48px)]' : 'h-[min(60%,560px)]'}">
	{#if error}
		<div class="grid h-full place-items-center p-6 text-center">
			<div>
				<p class="text-danger">Couldn't start the call: {error}</p>
				<button class="btn-soft mt-3" onclick={end}>Close</button>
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
		<div class="grid h-full place-items-center text-muted"><span class="icon-[lucide--loader-circle] size-6 animate-spin"></span></div>
	{/if}
	<div class="absolute top-2 right-2 flex gap-1">
		<button class="icon-btn bg-black/40 text-white backdrop-blur hover:bg-black/60 hover:text-white" title={expanded ? 'Shrink' : 'Expand'} onclick={() => (expanded = !expanded)}>
			<span class="{expanded ? 'icon-[lucide--minimize-2]' : 'icon-[lucide--maximize-2]'} size-4"></span>
		</button>
		<button class="icon-btn bg-danger text-white hover:bg-danger hover:brightness-110 hover:text-white" title="Leave call" onclick={end}>
			<span class="icon-[lucide--phone-off] size-4"></span>
		</button>
	</div>
</div>
