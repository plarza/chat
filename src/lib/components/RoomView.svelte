<script lang="ts">
	import { lastEditable } from '#lib/client/compose.svelte.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { rooms, shortName, ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import Composer from './Composer.svelte';
	import MemberPane from './MemberPane.svelte';
	import ThreadPane from './ThreadPane.svelte';
	import PinnedPane from './PinnedPane.svelte';
	import SearchPane from './SearchPane.svelte';
	import SettingsPane from './SettingsPane.svelte';
	import Timeline from './Timeline.svelte';
	import { toast } from './Toast.svelte';
	import CallView from './CallView.svelte';
	import { tip } from '#lib/client/tooltip.ts';
	import { untrack } from 'svelte';
	import { declineInvite, unignoreUser } from '#lib/client/actions.ts';
	import { people } from '#lib/client/people.svelte.ts';
	import { Conversation } from '#lib/client/conversation.svelte.ts';
	import { openMenu, type MenuItem } from './Menu.svelte';
	import { touch } from '#lib/client/device.ts';

	let { roomId }: { roomId: string } = $props();

	const room = $derived(rooms.get(roomId));
	// Just opened: a pane already open comes along with the room, fading in with it, not sliding.
	let fresh = $state(true);
	$effect(() => {
		const t = setTimeout(() => (fresh = false), 400);
		return () => clearTimeout(t);
	});
	let composer = $state<ReturnType<typeof Composer>>();
	let dragging = $state(0);
	let joining = $state(false);
	let visit = $state.raw<Conversation>();
	const view = $derived(visit?.live);
	const invited = $derived(room?.membership === 'invited');

	$effect(() => {
		if (invited) return;
		const current = new Conversation(roomId, () => toast('Couldn’t load that message', 'danger'));
		visit = current;
		return () => {
			current.destroy();
			visit = undefined;
		};
	});

	$effect(() => {
		const request = ui.focus;
		const screen = visit;
		if (!screen || !request || request.roomId !== roomId) return;
		ui.focus = undefined;
		untrack(() => screen.jump(request.eventId));
	});

	const lastOwn = () => lastEditable(view?.items);

	async function accept() {
		joining = true;
		try {
			await sdk.joinRoom({ idOrAlias: roomId });
			// A space has no chat of its own: show its chats.
			if (ui.roomId === roomId && room?.isSpace) ui.go(roomId);
		} catch (e) {
			toast((e as Error).message, 'danger');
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

	/** On a phone the header has room for three buttons; the rest are in this menu. */
	function moreMenu(e: MouseEvent) {
		if (!room) return;
		const items: MenuItem[] = [
			{ label: 'Video call', icon: 'icon-[lucide--video]', action: () => ui.call(roomId, false) },
		];
		if (!solo) items.push({ label: 'Members', icon: 'icon-[lucide--users]', action: () => ui.togglePane('members') });
		if (room.pinned.length) items.push({ label: `Pinned messages (${room.pinned.length})`, icon: 'icon-[lucide--pin]', action: () => ui.togglePane('pins') });
		items.push({ label: 'Settings', icon: 'icon-[lucide--settings]', action: () => ui.openRoomSettings(roomId) });
		openMenu(e, items);
	}
	const inCall = $derived(ui.callRoom === roomId);

	// The header and composer float over the timeline; it pads itself by their heights (and by a
	// pane's width, when one floats over the right).
	let composerH = $state(0);
	let roomy = $state(typeof innerWidth === 'number' ? innerWidth >= 1100 : true);
	// A conversation between two people has no member list worth showing.
	const solo = $derived(!!room?.isDm && room.memberCount <= 2);
	const pane = $derived.by(() => {
		const p = ui.pane;
		if (p?.kind === 'members' && (solo || room?.membership !== 'joined')) return;
		if (p?.kind === 'pins' && !room?.pinned.length) return;
		return p;
	});
	// The tools group's buttons: search and settings, pinned when there are pins, members unless it's just two of you.
	const toolCells = $derived(2 + (room?.pinned.length ? 1 : 0) + (solo ? 0 : 1) + (pane?.kind === 'thread' ? 1 : 0));
	// Below 1100px a pane overlays the room rather than squeezing it.
	const paneW = $derived(!roomy || !pane ? 0 : 344);
</script>


{#snippet intro()}
	{#if room}
		<div class="px-5 pt-16 pb-6">
			<Avatar mxc={room.avatarUrl} name={room.name} id={dmPeer?.userId ?? room.id} size={64}  />
			<h2 class="mt-4 text-2xl font-semibold tracking-tight">{room.name}</h2>
			{#if room.topic}<p class="mt-1 max-w-xl text-muted">{room.topic}</p>{/if}
		</div>
	{/if}
{/snippet}

<div class="room-shell relative flex min-w-0 flex-1" data-fresh={fresh ? '' : undefined} style="--comp-h: {composerH}px; --pane-w: {paneW}px">
	<section
		class="relative flex min-w-0 flex-1 flex-col bg-main"
		aria-label={room?.name}
		ondragenter={(e) => e.dataTransfer?.types.includes('Files') && dragging++}
		ondragleave={() => (dragging = Math.max(0, dragging - 1))}
		ondragover={(e) => e.preventDefault()}
		{ondrop}
	>
		<header
			class="room-pill box-content flex h-14 shrink-0 items-center gap-1 pt-[env(safe-area-inset-top)] pr-2 pl-4 shadow-[0_1px_0_var(--color-line)] max-md:material max-md:pl-1 md:absolute md:top-2.5 md:z-30 md:box-border md:p-0 md:shadow-none {inCall
				? 'relative z-20'
				: 'absolute inset-x-0 top-0 z-20 md:left-auto'} {room?.membership === 'joined' ? '' : 'md:hidden'}"
		>
			<button class="icon-btn -mr-0.5 w-8 md:hidden" aria-label="Back" onclick={() => (ui.mobileView = 'list')}><span class="icon-[lucide--chevron-left] size-7 text-fg"></span></button>
			<button class="flex min-w-0 items-center gap-1 rounded-lg max-md:-my-1 max-md:py-1 max-md:pr-2 md:hidden" onclick={() => room && ui.openRoomSettings(roomId)} tabindex={touch ? 0 : -1}>
				<span class="mr-1 shrink-0">
					{#if room?.isDm}
						<Avatar mxc={room.avatarUrl} name={room.name} id={dmPeer?.userId ?? room.id} size={28} presenceOf={dmPeer && room.heroes.length === 1 ? dmPeer.userId : undefined} />
					{:else if room}
						<Avatar mxc={room.avatarUrl} name={room.name} id={room.id} size={28} />
					{/if}
				</span>
				<h1 class="shrink truncate text-base font-semibold tracking-tight">{room?.name ?? roomId}</h1>
				{#if room?.isEncrypted}<span class="icon-[lucide--lock] ml-0.5 size-3 shrink-0 text-subtle"></span>{/if}
			</button>
			<span class="flex-1 md:hidden"></span>
			{#if room?.membership === 'joined'}
				<!-- On a wide screen, two groups spanning the sidebar under them: calling, then the room’s tools. -->
				<div class="tools max-md:contents" style="--cells: 2">
					<button class="icon-btn {room.call.active && !inCall ? 'text-accent hover:text-accent' : ''}" use:tip={{ text: inCall && ui.callVoice ? 'In a voice call' : room.call.active ? 'Join call' : 'Voice call', side: 'bottom' }} aria-label={room.call.active && !inCall ? 'Join call' : 'Voice call'} aria-pressed={inCall && ui.callVoice} onclick={() => ui.call(roomId, true)}>
						<span class="icon-[lucide--phone] size-5"></span>
					</button>
					<button class="icon-btn max-md:hidden" use:tip={{ text: inCall && !ui.callVoice ? 'In a video call' : 'Video call', side: 'bottom' }} aria-label="Video call" aria-pressed={inCall && !ui.callVoice} onclick={() => ui.call(roomId, false)}>
						<span class="icon-[lucide--video] size-5"></span>
					</button>
				</div>
				<div class="tools max-md:contents" style="--cells: {toolCells}">
					{#if pane?.kind === 'thread'}
						<!-- An open thread is a pane like the others: pressed here, and pressing it closes it. -->
						<button class="icon-btn max-md:hidden" use:tip={{ text: 'Close thread', side: 'bottom' }} aria-label="Close thread" aria-pressed="true" onclick={() => ui.closePane()}>
							<span class="icon-[lucide--messages-square] size-5"></span>
						</button>
					{/if}
					<button class="icon-btn" use:tip={{ text: 'Search', side: 'bottom' }} aria-label="Search" aria-pressed={pane?.kind === 'search'} onclick={() => ui.togglePane('search')}>
						<span class="icon-[lucide--search] size-5"></span>
					</button>
					{#if room.pinned.length}
						<button class="icon-btn relative max-md:hidden" use:tip={{ text: 'Pinned messages', side: 'bottom' }} aria-label="Pinned messages" aria-pressed={pane?.kind === 'pins'} onclick={() => ui.togglePane('pins')}>
							<span class="icon-[lucide--pin] size-5"></span>
						</button>
					{/if}
					{#if !solo}
						<button class="icon-btn max-md:hidden" use:tip={{ text: 'Members', side: 'bottom' }} aria-label="Members" aria-pressed={pane?.kind === 'members'} onclick={() => ui.togglePane('members')}>
							<span class="icon-[lucide--users] size-5"></span>
						</button>
					{/if}
					<button class="icon-btn max-md:hidden" use:tip={{ text: 'Settings', side: 'bottom' }} aria-label="Room settings" aria-pressed={pane?.kind === 'settings'} onclick={() => ui.openSettings('chat', true)}>
						<span class="icon-[lucide--settings] size-5"></span>
					</button>
				</div>
				<button class="icon-btn md:hidden" aria-label="More" onclick={moreMenu}>
					<span class="icon-[lucide--ellipsis] size-5"></span>
				</button>
			{/if}
		</header>

		{#if inCall && room}
			<CallView {roomId} voiceOnly={ui.callVoice} />
		{/if}

		{#if room?.membership === 'invited'}
			<div class="grid flex-1 place-items-center p-6">
				<div class="max-w-sm text-center">
					<Avatar mxc={room.avatarUrl} name={room.name} id={room.id} size={64} shape={room.isSpace ? 'squircle' : 'circle'} />
					<h2 class="mt-4 text-xl font-semibold tracking-tight text-balance">{room.name}</h2>
					{#if room.topic}<p class="mx-auto mt-1.5 line-clamp-3 max-w-[340px] text-[14px] leading-snug text-balance text-muted">{room.topic}</p>{/if}
					<p class="mt-2 text-[13px] text-subtle tabular-nums">
						{#if room.inviterId}Invited by <span class="font-medium text-muted">{room.inviterName ?? shortName(room.inviterId)}</span>{/if}{#if room.inviterId && room.memberCount > 1}{' · '}{/if}{#if room.memberCount > 1}{room.memberCount.toLocaleString()} members{/if}
					</p>
					<div class="mt-6 flex justify-center gap-2">
						<button class="btn-soft btn-lg" onclick={() => declineInvite(roomId)}>Decline</button>
						<button class="btn-primary btn-lg" disabled={joining} onclick={accept}>
							{#if joining}<span class="icon-[lucide--loader-circle] size-4 animate-spin"></span>{/if}Accept
						</button>
					</div>
				</div>
			</div>
		{:else if visit}
			{#key visit.display}
				<Timeline view={visit.display} {roomId} {intro} focus={visit.focus} onpresent={() => visit?.present()} />
			{/key}
			<div class="composer-dock pointer-events-none absolute inset-x-0 bottom-0 z-20 *:pointer-events-auto" style="padding-right: var(--pane-w)" bind:clientHeight={composerH}>
				{#if dmPeer && people.ignored.includes(dmPeer.userId)}
					<div class="floating mx-4 mb-2 flex items-center gap-3 py-2 pr-2 pl-3 text-sm text-warning">
						<span class="icon-[lucide--eye-off] size-4 shrink-0"></span>
						<span class="min-w-0 flex-1">You’re ignoring {dmPeer.displayName ?? shortName(dmPeer.userId)}, so their messages are hidden.</span>
						<button class="btn-soft h-8 shrink-0 px-3" onclick={() => unignoreUser(dmPeer.userId, roomId)}>Unignore</button>
					</div>
				{/if}
				<div class="read-col">
					<Composer bind:this={composer} {roomId} placeholder={`Message ${room?.name ?? ''}`} {lastOwn} disabled={!visit.canSend} />
				</div>
			</div>
		{/if}

		{#if dragging > 0}
			<div class="animate-fade pointer-events-none absolute inset-3 z-30 grid place-items-center rounded-xl border-2 border-dashed border-line-strong bg-main/80 backdrop-blur-[2px]">
				<span class="icon-[lucide--upload] size-8 text-fg"></span>
			</div>
		{/if}
	</section>

	{#if pane?.kind === 'thread' && view}
		<ThreadPane {roomId} root={pane.root} main={view} />
	{:else if pane?.kind === 'settings'}
		<SettingsPane {roomId} tab={pane.tab} />
	{:else if pane?.kind === 'search'}
		<SearchPane {roomId} />
	{:else if pane?.kind === 'pins'}
		<PinnedPane {roomId} />
	{:else if pane?.kind === 'members'}
		<MemberPane {roomId} />
	{/if}
</div>

<svelte:window onresize={() => (roomy = innerWidth >= 1100)} onkeydown={(e) => e.key === 'Escape' && pane?.kind === 'thread' && !document.querySelector('dialog[open]') && ui.closePane()} />
