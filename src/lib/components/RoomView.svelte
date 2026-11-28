<script lang="ts">
	import type { TEvent } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { rooms, shortName, TimelineView, ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import Composer from './Composer.svelte';
	import MemberPane from './MemberPane.svelte';
	import ThreadPane from './ThreadPane.svelte';
	import PinnedPane from './PinnedPane.svelte';
	import SearchPane from './SearchPane.svelte';
	import Timeline from './Timeline.svelte';
	import CallView from './CallView.svelte';
	import { tip } from '#lib/client/tooltip.ts';
	import { untrack } from 'svelte';
	import { declineInvite, unignoreUser } from '#lib/client/actions.ts';
	import { people } from '#lib/client/people.svelte.ts';
	import { emotes } from '#lib/client/emotes.svelte.ts';
	import { openRoomSettings } from './RoomSettings.svelte';

	let { roomId }: { roomId: string } = $props();

	const room = $derived(rooms.get(roomId));
	let view = $state<TimelineView>();
	let composer = $state<ReturnType<typeof Composer>>();
	let dragging = $state(0);
	let canSend = $state(true);
	let joining = $state(false);

	// Only the membership matters here: the room summary changes on every message, and
	// depending on it would rebuild the timeline each time.
	const membership = $derived(room?.membership);

	$effect(() => {
		if (membership === 'invited') return;
		const v = new TimelineView(roomId);
		view = v;
		return () => {
			v.destroy();
			view = undefined;
		};
	});

	// Jumping to a message: the live timeline scrolls to it if it's loaded; otherwise a timeline
	// around it takes its place until you go back to the present.
	let focused = $state<TimelineView>();
	let focus = $state<{ id: string; n: number }>();
	$effect(() => {
		const f = ui.focus;
		if (!f || f.roomId !== roomId || !view) return;
		untrack(() => {
			const loaded = view!.items.some((i) => i.kind === 'event' && i.eventId === f.eventId);
			focused?.destroy();
			focused = loaded ? undefined : new TimelineView(roomId, `at:${f.eventId}`);
			focus = { id: f.eventId, n: f.n };
		});
	});
	function present() {
		focused?.destroy();
		focused = undefined;
		focus = undefined;
		ui.focus = undefined;
	}
	$effect(() => () => focused?.destroy());
	// Sending while looking at old history goes back to the present.
	let lastLive: string | undefined;
	$effect(() => {
		const last = view?.items.at(-1);
		if (!last || last.id === lastLive) return;
		const own = last.kind === 'event' && last.isOwn && last.isLocal;
		if (lastLive && own && untrack(() => focused)) present();
		lastLive = last.id;
	});

	$effect(() => {
		if (membership === 'joined') void emotes.loadRoom(roomId);
	});

	$effect(() => {
		canSend = true;
		if (membership === 'joined') sdk.permissions(roomId).then((p) => (canSend = p.canSend)).catch(() => {});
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
		<div class="px-5 pt-16 pb-6">
			<Avatar mxc={room.avatarUrl} name={room.name} id={dmPeer?.userId ?? room.id} size={64} shape={room.isDm ? 'circle' : 'squircle'} />
			<h2 class="mt-4 text-2xl font-semibold tracking-tight">{room.name}</h2>
			{#if room.topic}<p class="mt-1 max-w-xl text-muted">{room.topic}</p>{/if}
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
		<header class="flex h-14 shrink-0 items-center gap-1 border-b border-line pr-2 pl-4">
			<button class="icon-btn -ml-1 md:hidden" aria-label="Back" onclick={() => (ui.mobileView = 'list')}><span class="icon-[lucide--arrow-left] size-[18px]"></span></button>
			<span class="mr-1 shrink-0">
				{#if room?.isDm}
					<Avatar mxc={room.avatarUrl} name={room.name} id={dmPeer?.userId ?? room.id} size={28} />
				{:else}
					<span class="icon-[lucide--hash] block size-5 text-subtle"></span>
				{/if}
			</span>
			<h1 class="shrink-0 truncate text-base font-semibold tracking-tight">{room?.name ?? roomId}</h1>
			{#if room?.isEncrypted}<span class="icon-[lucide--lock] ml-0.5 size-3 shrink-0 text-subtle"></span>{/if}
			{#if room?.topic}
				<p class="ml-2 min-w-0 flex-1 truncate border-l border-line-strong pl-3 text-sm text-muted max-md:hidden" title={room.topic}>{room.topic}</p>
				<span class="flex-1 md:hidden"></span>
			{:else}
				<span class="flex-1"></span>
			{/if}
			{#if room?.membership === 'joined'}
				<button class="icon-btn" use:tip={{ text: room.call.active ? 'Join call' : 'Voice call', side: 'bottom' }} aria-label={room.call.active ? 'Join call' : 'Voice call'} onclick={() => ((ui.callVoice = true), (ui.callRoom = roomId))}>
					<span class="icon-[lucide--phone] size-5 {room.call.active ? 'text-success' : ''}"></span>
				</button>
				<button class="icon-btn" use:tip={{ text: 'Video call', side: 'bottom' }} aria-label="Video call" onclick={() => ((ui.callVoice = false), (ui.callRoom = roomId))}>
					<span class="icon-[lucide--video] size-5"></span>
				</button>
				<button class="icon-btn" use:tip={{ text: 'Search', side: 'bottom' }} aria-label="Search" aria-pressed={ui.search} onclick={() => ((ui.search = !ui.search), (ui.pins = false), (ui.threadRoot = undefined))}>
					<span class="icon-[lucide--search] size-5"></span>
				</button>
				{#if room.pinned.length}
					<button class="icon-btn relative" use:tip={{ text: 'Pinned messages', side: 'bottom' }} aria-label="Pinned messages" aria-pressed={ui.pins} onclick={() => ((ui.pins = !ui.pins), (ui.search = false), (ui.threadRoot = undefined))}>
						<span class="icon-[lucide--pin] size-5"></span>
						<span class="absolute top-1 right-1 min-w-3.5 rounded-full bg-accent px-0.5 text-center text-[10px] leading-3.5 font-semibold text-accent-fg tabular-nums">{room.pinned.length}</span>
					</button>
				{/if}
				<button class="icon-btn" use:tip={{ text: 'Settings', side: 'bottom' }} aria-label="Room settings" onclick={() => openRoomSettings(roomId)}>
					<span class="icon-[lucide--settings] size-5"></span>
				</button>
				<button class="icon-btn" use:tip={{ text: 'Members', side: 'bottom' }} aria-label="Members" aria-pressed={ui.members} onclick={() => ui.toggleMembers()}>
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
					<Avatar mxc={room.avatarUrl} name={room.name} id={room.id} size={64} shape={room.isDm ? 'circle' : 'squircle'} />
					<h2 class="mt-4 text-xl font-semibold tracking-tight">{room.name}</h2>
					{#if room.inviterId}<p class="mt-1 text-[13px] text-muted">Invited by {room.inviterName ?? shortName(room.inviterId)}</p>{/if}
					<div class="mt-6 flex justify-center gap-2">
						<button class="btn-soft btn-lg" onclick={() => declineInvite(roomId)}>Decline</button>
						<button class="btn-primary btn-lg" disabled={joining} onclick={accept}>
							{#if joining}<span class="icon-[lucide--loader-circle] size-4 animate-spin"></span>{/if}Accept
						</button>
					</div>
				</div>
			</div>
		{:else if view}
			{#key focused ?? view}
				<Timeline view={focused ?? view} {roomId} {intro} {focus} onpresent={present} />
			{/key}
			{#if dmPeer && people.ignored.includes(dmPeer.userId)}
				<div class="mx-4 mb-2 flex items-center gap-3 rounded-lg bg-warning/10 py-2 pr-2 pl-3 text-sm text-warning">
					<span class="icon-[lucide--eye-off] size-4 shrink-0"></span>
					<span class="min-w-0 flex-1">You’re ignoring {dmPeer.displayName ?? shortName(dmPeer.userId)}, so their messages are hidden.</span>
					<button class="btn-soft h-8 shrink-0 px-3" onclick={() => unignoreUser(dmPeer.userId, roomId)}>Unignore</button>
				</div>
			{/if}
			<Composer bind:this={composer} {roomId} placeholder={`Message ${room?.isDm ? '@' : '#'}${room?.name ?? ''}`} {lastOwn} disabled={!canSend} />
		{/if}

		{#if dragging > 0}
			<div class="animate-fade pointer-events-none absolute inset-3 z-30 grid place-items-center rounded-xl border-2 border-dashed border-accent/60 bg-main/80 backdrop-blur-[2px]">
				<span class="icon-[lucide--upload] size-8 text-accent"></span>
			</div>
		{/if}
	</section>

	{#if ui.threadRoot && view}
		<ThreadPane {roomId} root={ui.threadRoot} main={view} />
	{:else if ui.search}
		<SearchPane {roomId} />
	{:else if ui.pins && room?.pinned.length}
		<PinnedPane {roomId} />
	{:else if ui.members && room?.membership === 'joined'}
		<MemberPane {roomId} />
	{/if}
</div>

<svelte:window onkeydown={(e) => e.key === 'Escape' && ui.threadRoot && !document.querySelector('dialog[open]') && ui.openThread(undefined)} />
