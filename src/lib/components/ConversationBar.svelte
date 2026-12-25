<script lang="ts">
	import { openMenu, tip } from '#ui';
	import type { RoomSummary } from '#lib/protocol.ts';
	import { layout } from '#lib/client/prefs.svelte.ts';
	import { ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';

	let { room, active }: { room: RoomSummary; active?: string } = $props();
	type Tool = {
		key: string; label: string; icon: string; invoke: () => void;
		pressed?: boolean; hint?: string; menuLabel?: string;
	};
	const calling = $derived(ui.callRoom === room.id);
	const join = $derived(room.call.active && !calling);
	const peer = $derived(room.isDm ? room.heroes[0]?.userId : undefined);
	const voice = $derived<Tool>({
		key: 'voice', label: join ? 'Join call' : 'Voice call', icon: 'icon-[lucide--phone]',
		hint: calling && ui.callVoice ? 'In a voice call' : undefined,
		pressed: calling && ui.callVoice, invoke: () => ui.call(room.id, true)
	});
	const video = $derived<Tool>({
		key: 'video', label: 'Video call', icon: 'icon-[lucide--video]',
		hint: calling && !ui.callVoice ? 'In a video call' : undefined,
		pressed: calling && !ui.callVoice, invoke: () => ui.call(room.id, false)
	});
	const actions = $derived.by(() => {
		const tools: Tool[] = [];
		function pane(key: 'search' | 'pins' | 'members', label: string, icon: string, menuLabel?: string) {
			tools.push({key, label, icon, menuLabel, pressed: active === key, invoke: () => ui.togglePane(key)});
		}
		if (active === 'thread' && !layout.narrow) tools.push({
			key:'thread', label:'Close thread', icon:'icon-[lucide--messages-square]', pressed:true, invoke: () => ui.closePane()
		});
		pane('search', 'Search', 'icon-[lucide--search]');
		if (room.pinned.length) pane('pins', 'Pinned messages', 'icon-[lucide--pin]', 'Pinned messages (' + room.pinned.length + ')');
		if (!room.isDm || room.memberCount > 2) pane('members', 'Members', 'icon-[lucide--users]');
		tools.push({
			key:'settings', label:'Room settings', menuLabel:'Settings', hint:'Settings', icon:'icon-[lucide--settings]',
			pressed:active === 'settings', invoke: () => layout.narrow ? ui.openRoomSettings(room.id) : ui.openSettings('chat', true)
		});
		return tools;
	});

	function overflow(event: MouseEvent) {
		const items = [video, ...actions.filter(tool => tool.key !== 'search')];
		openMenu(event, items.map(tool => ({label:tool.menuLabel ?? tool.label, icon:tool.icon, run:tool.invoke})));
	}
</script>

{#snippet button(tool: Tool)}
	<button class="icon-btn {tool.key === 'voice' && join ? 'text-accent hover:text-accent' : ''}"
		aria-label={tool.label} aria-pressed={tool.pressed} onclick={tool.invoke}
		{@attach tip(tool.hint ?? tool.label, 'bottom')}>
		<span class="{tool.icon} size-5"></span>
	</button>
{/snippet}

{#if layout.narrow}
	<header class="room-pill material z-20 box-content flex h-14 shrink-0 items-center gap-1 pt-[env(safe-area-inset-top)] pr-2 pl-1 shadow-[0_1px_0_var(--color-line)] {calling ? 'relative' : 'absolute inset-x-0 top-0'}">
		<button class="icon-btn -mr-0.5 w-8" aria-label="Back" onclick={() => ui.mobileView = 'list'}>
			<span class="icon-[lucide--chevron-left] size-7 text-fg"></span>
		</button>
		<button class="-my-1 flex min-w-0 items-center gap-1 rounded-lg py-1 pr-2" onclick={() => ui.openRoomSettings(room.id)}>
			<span class="mr-1 flex shrink-0">
				<Avatar id={peer ?? room.id} mxc={room.avatarUrl} name={room.name} size={28}
					presenceOf={room.heroes.length === 1 ? peer : undefined} />
			</span>
			<h1 class="shrink truncate text-base font-semibold tracking-tight">{room.name}</h1>
			{#if room.isEncrypted}<span class="icon-[lucide--lock] ml-0.5 size-3 shrink-0 text-subtle"></span>{/if}
		</button>
		<span class="flex-1"></span>
		{#if room.membership === 'joined'}
			{@render button(voice)}
			{@render button(actions[0])}
			<button aria-label="More" class="icon-btn" onclick={overflow}><span class="icon-[lucide--ellipsis] size-5"></span></button>
		{/if}
	</header>
{:else if room.membership === 'joined'}
	<!-- Over the column the messages are in, in the band they fade out under. -->
	{#if !calling}
		<div class="pointer-events-none absolute inset-x-0 top-2.5 z-20" style="padding-right: var(--pane-w)">
			<div class="read-col">
				<button class="title pointer-events-auto ml-2.5 flex h-10 max-w-[min(50%,24rem)] items-center gap-2.5 rounded-full pr-4 pl-1.5 text-left transition-colors hover:bg-hover" onclick={() => ui.openSettings('chat', true)}>
					<Avatar id={peer ?? room.id} mxc={room.avatarUrl} name={room.name} size={30} presenceOf={room.heroes.length === 1 ? peer : undefined} />
					<span class="min-w-0">
						<h1 class="flex items-center gap-1 text-[14.5px] leading-[18px] font-semibold tracking-[-0.01em]"><span class="truncate">{room.name}</span>{#if room.isEncrypted}<span class="icon-[lucide--lock] size-3 shrink-0 text-subtle" aria-label="Encrypted"></span>{/if}</h1>
						{#if !room.isDm && room.memberCount > 1}<span class="block truncate text-[12px] leading-[15px] text-subtle">{room.memberCount.toLocaleString()} members</span>{/if}
					</span>
				</button>
			</div>
		</div>
	{/if}
	<header class="room-pill absolute top-2.5 right-0 z-30 flex h-14 shrink-0 items-center gap-1">
		<div class="tools" style="--cells: 2">{@render button(voice)}{@render button(video)}</div>
		<div class="tools" style="--cells: {actions.length}">
			{#each actions as tool (tool.key)}{@render button(tool)}{/each}
		</div>
	</header>
{/if}
