<script lang="ts">
	import { onDestroy } from 'svelte';
	import type { RoomSummary } from '#lib/protocol.ts';
	import { layout, prefs } from '#lib/client/prefs.svelte.ts';
	import { prefetchRoom, ui } from '#lib/client/state.svelte.ts';
	import { composerFor } from '#lib/client/compose.svelte.ts';
	import { unreadState } from '#lib/client/inbox.ts';
	import { pieces } from '#lib/client/snippet.ts';
	import { short } from '#lib/client/format.ts';
	import Thumb from './Thumb.svelte';
	import MxcImage from './MxcImage.svelte';
	import Avatar from './Avatar.svelte';

	let { room, menu }: {
		room: RoomSummary;
		menu: (event: MouseEvent, room: RoomSummary) => void;
	} = $props();
	const active = $derived(ui.roomId === room.id && (!layout.narrow || ui.mobileView === 'room'));
	const unread = $derived(unreadState(room));
	const invited = $derived(room.membership === 'invited');
	const muted = $derived(room.notificationMode === 'mute');
	const hero = $derived(room.isDm ? room.heroes[0]?.userId : undefined);
	const latest = $derived(!prefs.showUpdates && room.latest?.update ? room.lastMessage : room.latest);
	/** Who said it, in a chat of several. */
	const by = $derived(!invited && latest && !latest.isOwn && !latest.update && !latest.isEvent && !room.isDm && latest.text ? latest.senderName : undefined);
	const draft = $derived(active || invited ? '' : composerFor(room.id).draft.trim());
	const text = $derived.by(() => {
		if (!invited) return latest?.text || room.topic || (room.empty ? 'No messages yet' : '');
		if (room.isSpace) return room.inviterName ? 'Space · ' + room.inviterName : 'Space';
		return room.isDm || !room.inviterName ? 'Invited you to chat' : 'Invited by ' + room.inviterName;
	});

	let timer: ReturnType<typeof setTimeout> | undefined;
	const cancel = () => clearTimeout(timer);
	function anticipate(event: PointerEvent) {
		cancel();
		if (event.pointerType === 'mouse') timer = setTimeout(() => prefetchRoom(room.id), 80);
	}
	onDestroy(cancel);
</script>

<button class={['row h-[60px] w-full gap-3 rounded-full pr-4 pl-[9px]', { 'bg-accent-soft': invited && !active, 'dim': muted && !active }]}
	aria-current={active ? 'page' : undefined} data-unread={unread}
	onpointerenter={anticipate} onpointerleave={cancel}
	onpointerdown={() => { cancel(); prefetchRoom(room.id); }}
	onclick={() => ui.open(room.id)} oncontextmenu={(e) => menu(e, room)}>
	<Avatar id={hero ?? room.id} mxc={room.avatarUrl} name={room.name} size={42}
		shape={room.isSpace ? 'squircle' : 'circle'}
		presenceOf={room.heroes.length === 1 ? hero : undefined} />
	<span class="min-w-0 flex-1 text-left">
		<span class="flex items-baseline gap-2">
			<span class="flex-1 truncate text-[15px] leading-5 tracking-[-0.01em] text-fg {unread ? 'font-bold' : 'font-medium'}">{room.name}</span>
			{#if latest}<span class="text-[12px] font-medium {unread ? 'text-accent' : 'text-subtle'}">{short(latest.ts)}</span>{/if}
		</span>
		<span class="mt-[3px] flex items-center gap-2 text-[13.5px] leading-[18px] text-subtle">
			{#if room.typing?.length}
				<span class="flex-1 truncate text-accent">{room.typing.length > 2 ? 'Several people are typing…' : `${room.typing.join(', ')} ${room.typing.length > 1 ? 'are' : 'is'} typing…`}</span>
			{:else if draft}
				<span class="flex-1 truncate"><span class="font-medium text-accent">Draft:</span> {draft}</span>
			{:else}
				<span class="flex min-w-0 flex-1 items-center gap-1.5 {unread ? 'font-medium text-fg/85' : ''}">
					{#if !invited && latest?.isOwn && !latest.update}<span class="{latest.failed ? 'icon-[lucide--circle-alert] text-danger' : latest.sending ? 'icon-[lucide--clock] text-subtle' : 'icon-[lucide--check] text-accent'} size-3.5 shrink-0" aria-label={latest.failed ? 'Not sent' : latest.sending ? 'Sending' : 'Sent'}></span>{#if latest.failed}<span class="shrink-0 font-medium text-danger">Not sent</span>{/if}{/if}
					{#if latest?.thumb}<Thumb source={latest.thumb} size={18} />{/if}
					<span class="truncate">
						{#if !invited && latest?.emotes && latest.text === text}
							{#each pieces(text, '', latest.emotes, false) as piece, i (i)}
								{#if piece.mxc}<MxcImage mxc={piece.mxc} alt={piece.text} size={32} class="inline-block size-[16px] object-contain align-[-3px]" />{:else}{piece.text}{/if}
							{/each}
						{:else}{#if by}<span class="mr-1 text-fg/80">{by}:</span>{/if}{text}{/if}
					</span>
				</span>
			{/if}
			{#if room.call.active}<span class="icon-[lucide--audio-lines] size-4 shrink-0 text-accent"></span>{/if}
			{#if invited}
				<span class="pill h-7 bg-accent px-3.5 text-[13px] font-semibold text-accent-fg">Join</span>
			{:else if unread === 'mention'}
				<span class="badge">{room.isDm ? room.unread.notifications || '!' : room.unread.mentions ? '@ ' + room.unread.mentions : '!'}</span>
			{:else if unread && room.unread.notifications}
				<span class="badge bg-active text-fg">{room.unread.notifications}</span>
			{:else if unread}
				<span class="size-2 shrink-0 rounded-full bg-fg" aria-label="Unread"></span>
			{:else if muted}
				<span class="icon-[lucide--bell-off] size-3.5 shrink-0"></span>
			{/if}
		</span>
	</span>
</button>

<style>
	.dim { opacity: 0.6; }
</style>
