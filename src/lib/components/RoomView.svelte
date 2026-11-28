<script lang="ts">
	import type { TEvent } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { rooms, shortName, TimelineView, ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import Composer from './Composer.svelte';
	import MemberPane from './MemberPane.svelte';
	import ThreadPane from './ThreadPane.svelte';
	import Timeline from './Timeline.svelte';
	import CallView from './CallView.svelte';

	let { roomId }: { roomId: string } = $props();

	const room = $derived(rooms.get(roomId));
	let view = $state<TimelineView>();
	let composer = $state<ReturnType<typeof Composer>>();
	let dragging = $state(0);
	let canSend = $state(true);
	let joining = $state(false);

	$effect(() => {
		if (room?.membership === 'invited') return;
		const v = new TimelineView(roomId);
		view = v;
		return () => v.destroy();
	});

	$effect(() => {
		canSend = true;
		if (room?.membership === 'joined') sdk.permissions(roomId).then((p) => (canSend = p.canSend)).catch(() => {});
	});

	function lastOwn(): TEvent | undefined {
		const items = view?.items ?? [];
		for (let i = items.length - 1; i >= 0; i--) {
			const it = items[i];
			if (it.kind === 'event' && it.isOwn && it.editable && it.content.type === 'text') return it;
		}
	}

	async function accept() {
		joining = true;
		try {
			await sdk.joinRoom({ idOrAlias: roomId });
		} finally {
			joining = false;
		}
	}

	function ondrop(e: DragEvent) {
		e.preventDefault();
		dragging = 0;
		if (e.dataTransfer?.files.length) composer?.addFiles(e.dataTransfer.files);
	}

	const dmPeer = $derived(room?.isDm ? room.heroes[0] : undefined);
	const inCall = $derived(ui.callRoom === roomId);
</script>

{#snippet intro()}
	{#if room}
		<div class="px-4 pt-16 pb-4">
			<Avatar mxc={room.avatarUrl} name={room.name} id={dmPeer?.userId ?? room.id} size={72} shape={room.isDm ? 'circle' : 'squircle'} />
			<h2 class="mt-3 text-[28px] font-bold">{room.isDm ? room.name : `Welcome to ${room.name}`}</h2>
			<p class="mt-1 text-muted">
				{#if room.isDm}This is the beginning of your conversation with <span class="font-semibold text-fg">{room.name}</span>.{:else}This is the start of the room.{/if}
				{#if room.isEncrypted}<span class="mt-1 flex items-center gap-1.5 text-sm text-subtle"><span class="icon-[lucide--lock] size-3.5"></span>Messages here are end-to-end encrypted.</span>{/if}
			</p>
		</div>
	{/if}
{/snippet}

<div class="flex min-w-0 flex-1">
	<section
		class="relative flex min-w-0 flex-1 flex-col bg-main"
		aria-label={room?.name}
		ondragenter={(e) => e.dataTransfer?.types.includes('Files') && dragging++}
		ondragleave={() => (dragging = Math.max(0, dragging - 1))}
		ondragover={(e) => e.preventDefault()}
		{ondrop}
	>
		<header class="flex h-12 shrink-0 items-center gap-2 border-b border-line px-3 shadow-[0_1px_0_var(--color-line)]">
			<button class="icon-btn md:hidden" aria-label="Back" onclick={() => (ui.mobileView = 'list')}><span class="icon-[lucide--arrow-left] size-5"></span></button>
			{#if room?.isDm}
				<Avatar mxc={room.avatarUrl} name={room.name} id={dmPeer?.userId ?? room.id} size={24} />
			{:else}
				<span class="icon-[lucide--hash] size-5 shrink-0 text-subtle"></span>
			{/if}
			<h1 class="shrink-0 truncate font-semibold">{room?.name ?? roomId}</h1>
			{#if room?.topic}
				<span class="h-5 w-px shrink-0 bg-line-strong"></span>
				<p class="min-w-0 flex-1 truncate text-sm text-muted" title={room.topic}>{room.topic}</p>
			{:else}
				<span class="flex-1"></span>
			{/if}
			{#if room?.membership === 'joined'}
				<button class="icon-btn" title={room.call.active ? 'Join call' : 'Start voice call'} onclick={() => ((ui.callVoice = true), (ui.callRoom = roomId))}>
					<span class="icon-[lucide--phone] size-5 {room.call.active ? 'text-success' : ''}"></span>
				</button>
				<button class="icon-btn" title="Start video call" onclick={() => ((ui.callVoice = false), (ui.callRoom = roomId))}>
					<span class="icon-[lucide--video] size-5"></span>
				</button>
				<button class="icon-btn" title={ui.members ? 'Hide members' : 'Show members'} aria-pressed={ui.members} onclick={() => ui.toggleMembers()}>
					<span class="icon-[lucide--users] size-5"></span>
				</button>
			{/if}
		</header>

		{#if inCall && room}
			<CallView {roomId} voiceOnly={ui.callVoice} />
		{/if}

		{#if room?.membership === 'invited'}
			<div class="grid flex-1 place-items-center p-6">
				<div class="max-w-sm text-center">
					<Avatar mxc={room.avatarUrl} name={room.name} id={room.id} size={80} shape={room.isDm ? 'circle' : 'squircle'} />
					<h2 class="mt-4 text-xl font-semibold">{room.name}</h2>
					<p class="mt-1 text-muted">{room.inviterName ?? (room.inviterId ? shortName(room.inviterId) : 'Someone')} invited you{room.isDm ? ' to chat' : ''}.</p>
					<div class="mt-5 flex justify-center gap-2">
						<button class="btn-soft" onclick={() => sdk.rejectInvite(roomId)}>Decline</button>
						<button class="btn-primary" disabled={joining} onclick={accept}>
							{#if joining}<span class="icon-[lucide--loader-circle] size-4 animate-spin"></span>{/if}Accept
						</button>
					</div>
				</div>
			</div>
		{:else if view}
			{#key view}
				<Timeline {view} {roomId} {intro} />
			{/key}
			<Composer bind:this={composer} {roomId} placeholder={`Message ${room?.isDm ? '@' : '#'}${room?.name ?? ''}`} {lastOwn} disabled={!canSend} />
		{/if}

		{#if dragging > 0}
			<div class="animate-fade pointer-events-none absolute inset-2 z-30 grid place-items-center rounded-xl border-2 border-dashed border-accent bg-main/85">
				<div class="text-center">
					<span class="icon-[lucide--upload] size-10 text-accent"></span>
					<p class="mt-2 font-semibold">Upload to {room?.name}</p>
				</div>
			</div>
		{/if}
	</section>

	{#if ui.threadRoot && view}
		<ThreadPane {roomId} root={ui.threadRoot} main={view} />
	{:else if ui.members && room?.membership === 'joined'}
		<MemberPane {roomId} />
	{/if}
</div>

<svelte:window onkeydown={(e) => e.key === 'Escape' && ui.threadRoot && !document.querySelector('dialog[open]') && ui.openThread(undefined)} />
