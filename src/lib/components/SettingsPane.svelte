<script lang="ts">
	import { paneOut } from '#lib/client/motion.ts';
	// Settings in the right sidebar: the open chat's (from the gear) or yours (from your avatar).
	// Each is a menu whose rows open a page, with a way back.
	import { slideAway, swipeBack } from '#lib/client/gestures.ts';
	import { narrow } from '#lib/client/native.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { isChatTab, rooms, ui, type ChatSettingsTab } from '#lib/client/state.svelte.ts';
	import { toast } from './Toast.svelte';
	import RoomSettings from './RoomSettings.svelte';
	import AccountPages from './AccountPages.svelte';
	import Avatar from './Avatar.svelte';
	import SettingsHeader from './SettingsHeader.svelte';
	import SettingsList from './SettingsList.svelte';

	// A chat's settings need its room; yours open anywhere.
	let { roomId = '' }: { roomId?: string } = $props();

	let paneEl = $state<HTMLElement>();
	const closePane = () => (ui.settingsTab = undefined);
	const back = () => slideAway(paneEl, closePane);
	const room = $derived(rooms.get(roomId));
	const tab = $derived(ui.settingsTab ?? 'home');

	const CHAT: Record<Exclude<ChatSettingsTab, 'chat'>, { label: string; icon: string }> = {
		'room-notifications': { label: 'Notifications', icon: 'icon-[lucide--bell]' },
		room: { label: 'Name, topic and picture', icon: 'icon-[lucide--pencil]' },
		access: { label: 'Access', icon: 'icon-[lucide--lock]' },
		roles: { label: 'Roles', icon: 'icon-[lucide--shield-check]' },
		'room-emoji': { label: 'Emoji', icon: 'icon-[lucide--smile]' }
	};
	// Name, topic and picture open from the card at the top, which shows them.
	const chatItems = $derived(Object.entries(CHAT).filter(([id]) => id !== 'room').map(([id, t]) => ({ id, ...t, run: () => (ui.settingsTab = id as ChatSettingsTab) })));

	const MODES = [
		{ id: 'default', label: 'Default', hint: undefined },
		{ id: 'all', label: 'All messages', hint: undefined },
		{ id: 'mentions', label: 'Mentions only', hint: undefined },
		{ id: 'mute', label: 'Mute', hint: undefined }
	] as const;
	const mode = $derived(room?.notificationMode ?? 'default');
	function setMode(m: (typeof MODES)[number]['id']) {
		sdk.setNotificationMode({ roomId, mode: m }).catch((e) => toast(e.message, 'danger'));
	}

</script>

{#snippet heading(text: string)}
	<p class="label mt-7 mb-2 flex h-6 items-center first:mt-0">{text}</p>
{/snippet}

<aside bind:this={paneEl} use:swipeBack={{ enabled: narrow, onback: closePane }} out:paneOut class="pane animate-fade flex shrink-0 flex-col bg-sidebar" aria-label="Settings">
	{#if !isChatTab(tab)}
		<AccountPages {tab} go={(t) => (ui.settingsTab = t)} onback={narrow() ? back : undefined} />
	{:else}
		<SettingsHeader title={tab === 'chat' ? 'Chat settings' : CHAT[tab].label} onback={tab === 'chat' ? (narrow() ? back : undefined) : () => (ui.settingsTab = 'chat')} />
		<div class="settings-pane scroll min-h-0 flex-1 px-4 pb-8">
			{#key tab}
				<div class="section">
					{#if tab === 'chat'}
						<!-- The chat as a card, like you at the top of your settings: its picture, name and topic,
						     which it opens to change. -->
						<button class="mb-5 flex w-full items-center gap-3.5 rounded-[26px] bg-sunken p-4 text-left transition-[background-color,transform] duration-100 hover:bg-active active:scale-[0.985]" onclick={() => (ui.settingsTab = 'room')}>
							<Avatar mxc={room?.avatarUrl} name={room?.name ?? ''} id={room?.isDm ? (room.heroes[0]?.userId ?? roomId) : roomId} size={60} />
							<div class="min-w-0 flex-1">
								<p class="truncate text-[21px] leading-tight font-bold tracking-[-0.025em]">{room?.name}</p>
								{#if room?.topic}<p class="mt-0.5 line-clamp-2 text-[14.5px] leading-snug text-subtle">{room.topic}</p>{/if}
							</div>
							<span class="icon-[lucide--chevron-right] size-5 shrink-0 text-subtle"></span>
						</button>
						<SettingsList items={chatItems} />
					{:else if tab === 'room'}
						<RoomSettings embedded {roomId} show={['general', 'advanced']} />
					{:else if tab === 'access'}
						<RoomSettings embedded {roomId} show={['access']} />
					{:else if tab === 'roles'}
						<RoomSettings embedded {roomId} show={['roles', 'banned']} />
					{:else if tab === 'room-emoji'}
						<RoomSettings embedded {roomId} show={['emoji']} />
					{:else}
						{@render heading('Notify me about this chat')}
						<div class="settings-group">
							{#each MODES as m (m.id)}
								<button class="setting w-full text-left" aria-pressed={mode === m.id} onclick={() => setMode(m.id)}>
									<span class="min-w-0 flex-1">{m.label}</span>
									{#if mode === m.id}<span class="icon-[lucide--check] size-[18px] shrink-0 text-accent"></span>{/if}
								</button>
							{/each}
						</div>
						<button class="mt-3 flex h-9 items-center gap-1 px-4 text-[13.5px] font-medium text-muted hover:text-fg" onclick={() => (ui.settingsTab = 'notifications')}>
							Your notification settings<span class="icon-[lucide--chevron-right] size-4"></span>
						</button>
					{/if}
				</div>
			{/key}
		</div>
	{/if}
</aside>

