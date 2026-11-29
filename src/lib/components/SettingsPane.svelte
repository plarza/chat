<script lang="ts">
	// Settings in the right sidebar, one section at a time from a row of pills: the open chat's (from
	// the gear) or your account's (from your avatar), never mixed. Within each, sections that belong
	// together share a pill: a room's details and its IDs, its roles and bans; security and sessions.
	import { slideAway, swipeBack } from '#lib/client/gestures.ts';
	import { narrow } from '#lib/client/native.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { isChatTab, rooms, ui, type SettingsTab } from '#lib/client/state.svelte.ts';
	import { signOut } from '#lib/client/actions.ts';
	import { toast } from './Toast.svelte';
	import RoomSettings from './RoomSettings.svelte';
	import Settings from './Settings.svelte';

	let { roomId }: { roomId: string } = $props();

	let paneEl = $state<HTMLElement>();
	const closePane = () => (ui.settingsTab = undefined);
	const room = $derived(rooms.get(roomId));
	const tab = $derived(ui.settingsTab ?? 'room');

	// Two separate settings: the chat's, from the gear, and your account's, from your avatar.
	const CHAT: { id: SettingsTab; label: string }[] = [
		{ id: 'room', label: 'Room' },
		{ id: 'access', label: 'Access' },
		{ id: 'roles', label: 'Roles' },
		{ id: 'room-emoji', label: 'Emoji' },
		{ id: 'room-notifications', label: 'Notifications' }
	];
	const ACCOUNT: { id: SettingsTab; label: string }[] = [
		{ id: 'account', label: 'Account' },
		{ id: 'notifications', label: 'Notifications' },
		{ id: 'emoji', label: 'Emoji' },
		{ id: 'security', label: 'Security' },
		{ id: 'appearance', label: 'Appearance' }
	];
	const pills = $derived(isChatTab(tab) ? CHAT : ACCOUNT);

	const MODES = [
		{ id: 'default', label: 'Default', hint: 'Your general settings' },
		{ id: 'all', label: 'All messages', hint: undefined },
		{ id: 'mentions', label: 'Mentions only', hint: undefined },
		{ id: 'mute', label: 'Mute', hint: undefined }
	] as const;
	const mode = $derived(room?.notificationMode ?? 'default');
	function setMode(m: (typeof MODES)[number]['id']) {
		sdk.setNotificationMode({ roomId, mode: m }).catch((e) => toast(e.message, 'danger'));
	}

	// Keep the chosen pill in view, clear of the edges; fade an edge only where there's more.
	let strip = $state<HTMLElement>();
	let more = $state({ left: false, right: false });
	function measure() {
		if (!strip) return;
		more = { left: strip.scrollLeft > 1, right: strip.scrollLeft + strip.clientWidth < strip.scrollWidth - 1 };
	}
	$effect(() => {
		void tab;
		if (!strip) return;
		const el = strip.querySelector<HTMLElement>('[aria-current="page"]');
		if (!el) return;
		const s = strip.getBoundingClientRect();
		const r = el.getBoundingClientRect();
		if (r.left < s.left + 32) strip.scrollBy({ left: r.left - s.left - 32, behavior: 'smooth' });
		else if (r.right > s.right - 32) strip.scrollBy({ left: r.right - s.right + 32, behavior: 'smooth' });
		queueMicrotask(measure);
	});
</script>

{#snippet pill(t: { id: SettingsTab; label: string })}
	<button
		class="h-[34px] shrink-0 rounded-full px-3.5 text-[13.5px] font-medium transition-colors {tab === t.id ? 'bg-fg text-main' : 'bg-sunken text-muted hover:text-fg'}"
		aria-current={tab === t.id ? 'page' : undefined}
		onclick={() => (ui.settingsTab = t.id)}>{t.label}</button
	>
{/snippet}

{#snippet heading(text: string)}
	<p class="label mt-7 mb-2 flex h-6 items-center first:mt-0">{text}</p>
{/snippet}

<aside bind:this={paneEl} use:swipeBack={{ enabled: narrow, onback: closePane }} class="pane animate-fade flex shrink-0 flex-col bg-sidebar" aria-label="Settings">
	<header class="flex h-14 shrink-0 items-center gap-2 px-[12px] md:hidden">
		<button class="icon-btn -ml-1 w-8" aria-label="Back" onclick={() => slideAway(paneEl, closePane)}><span class="icon-[lucide--chevron-left] size-7 text-fg"></span></button>
		<h2 class="flex-1 text-[17px] font-semibold tracking-[-0.015em]">{isChatTab(tab) ? 'Chat settings' : 'Settings'}</h2>
	</header>

	<nav bind:this={strip} onscroll={measure} class:more-left={more.left} class:more-right={more.right} class="pills flex shrink-0 items-center gap-[6px] overflow-x-auto px-[12px] pb-3" aria-label="Settings sections">
		{#each pills as t (t.id)}{@render pill(t)}{/each}
	</nav>

	<div class="settings-pane scroll flex-1 px-[12px] pb-8">
		{#key tab}
			<div class="section">
				{#if tab === 'room'}
					<RoomSettings embedded {roomId} show={['general', 'advanced']} />
				{:else if tab === 'access'}
					<RoomSettings embedded {roomId} show={['access']} />
				{:else if tab === 'roles'}
					<RoomSettings embedded {roomId} show={['roles', 'banned']} />
				{:else if tab === 'room-emoji'}
					<RoomSettings embedded {roomId} show={['emoji']} />
				{:else if tab === 'emoji'}
					<Settings embedded show={['emoji']} />
				{:else if tab === 'notifications'}
					<Settings embedded show={['notifications']} />
				{:else if tab === 'room-notifications'}
					{@render heading('Notify me about this chat')}
					<div class="settings-group">
						{#each MODES as m (m.id)}
							<button class="setting w-full text-left" onclick={() => setMode(m.id)}>
								<span class="min-w-0 flex-1">
									<span class="block">{m.label}</span>
									{#if m.hint}<span class="block text-[13px] text-subtle">{m.hint}</span>{/if}
								</span>
								{#if mode === m.id}<span class="icon-[lucide--check] size-[18px] shrink-0 text-accent"></span>{/if}
							</button>
						{/each}
					</div>
					<button class="mt-3 flex h-9 items-center gap-1 px-4 text-[13.5px] font-medium text-muted hover:text-fg" onclick={() => (ui.settingsTab = 'notifications')}>
						Your notification settings<span class="icon-[lucide--chevron-right] size-4"></span>
					</button>
				{:else if tab === 'account'}
					<Settings embedded show={['account']} />
					<div class="settings-group mt-6">
						<button class="setting w-full text-left text-danger" onclick={signOut}>
							<span>Sign out</span><span class="icon-[lucide--log-out] size-[18px]"></span>
						</button>
					</div>
				{:else if tab === 'security'}
					<Settings embedded show={['security', 'sessions']} />
				{:else}
					<Settings embedded show={['appearance']} />
				{/if}
			</div>
		{/key}
	</div>
</aside>

<style>
	.pills {
		scrollbar-width: none;
	}
	.pills.more-right {
		mask-image: linear-gradient(to right, #000 calc(100% - 28px), transparent);
	}
	.pills.more-left {
		mask-image: linear-gradient(to left, #000 calc(100% - 28px), transparent);
	}
	.pills.more-left.more-right {
		mask-image: linear-gradient(to right, transparent, #000 28px, #000 calc(100% - 28px), transparent);
	}
	.pills::-webkit-scrollbar {
		display: none;
	}
</style>
