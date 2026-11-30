<script lang="ts">
	import { segmented } from '#lib/client/motion.ts';
	import type { NotificationSettingsState } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { prefs, SOUNDS, type Sound } from '#lib/client/prefs.svelte.ts';
	import { playSound } from '#lib/client/notifications.ts';
	import Toggle from './Toggle.svelte';
	import Select from './Select.svelte';
	import { toast } from './Toast.svelte';
	import { native } from '#lib/client/native.ts';
	import { nativePermission, requestNativeNotifications } from '#lib/client/notifications.ts';

	let s = $state<NotificationSettingsState>();
	let permission = $state(native ? nativePermission() : typeof Notification === 'undefined' ? 'unsupported' : Notification.permission);
	let keyword = $state('');

	const load = () => sdk.notificationSettings().then((v) => (s = v), (e) => toast(e.message, 'danger'));
	$effect(() => void load());

	async function set<K extends keyof NotificationSettingsState>(key: K, value: NotificationSettingsState[K]) {
		if (!s) return;
		s[key] = value;
		try {
			await sdk.setNotificationSetting({ key, value });
		} catch (e) {
			toast((e as Error).message, 'danger');
			void load();
		}
	}

	async function setDesktop(on: boolean) {
		if (on && native) permission = await requestNativeNotifications();
		else if (on && permission === 'default') permission = await Notification.requestPermission();
		prefs.set('notifications', on);
	}

	async function addKeyword(e: SubmitEvent) {
		e.preventDefault();
		const k = keyword.trim();
		if (!k || s?.keywords.includes(k)) return;
		keyword = '';
		try {
			await sdk.setKeyword({ keyword: k, on: true });
			await load();
		} catch (err) {
			toast((err as Error).message, 'danger');
		}
	}
	async function removeKeyword(k: string) {
		try {
			await sdk.setKeyword({ keyword: k, on: false });
			await load();
		} catch (err) {
			toast((err as Error).message, 'danger');
		}
	}
</script>

{#snippet mode(label: string, value: NotificationSettingsState['groups'], pick: (v: NotificationSettingsState['groups']) => void)}
	<div class="setting">
		<span>{label}</span>
		<span class="flex rounded-full bg-raised p-0.5" use:segmented>
			{#each [['all', 'All'], ['mentions', 'Mentions'], ['mute', 'Off']] as const as [id, text] (id)}
				<button class="h-8 rounded-full px-3 text-sm font-medium transition-colors {value === id ? 'bg-main text-fg shadow-[0_1px_2px_oklch(0_0_0/0.15)]' : 'text-muted hover:text-fg'}" aria-pressed={value === id} onclick={() => pick(id)}>{text}</button>
			{/each}
		</span>
	</div>
{/snippet}

{#snippet toggle(label: string, on: boolean, set: (on: boolean) => void, hint?: string, icon?: string)}
	<label class="setting cursor-pointer {icon ? 'iconed' : ''}">
		{#if icon}<span class="row-icon"><span class="{icon} size-[18px]"></span></span>{/if}
		<span class="min-w-0 flex-auto">
			<span class="block">{label}</span>
			{#if hint}<span class="block text-[13px] text-subtle">{hint}</span>{/if}
		</span>
		<Toggle checked={on} onchange={set} {label} />
	</label>
{/snippet}

{#if !s}
	<div class="flex justify-center py-16 text-subtle"><span class="icon-[lucide--loader-circle] size-5 animate-spin"></span></div>
{:else}
	<p class="label mt-8 mb-2 px-1">By default</p>
	<div class="settings-group">
		{@render mode('Groups', s.groups, (v) => set('groups', v))}
		{@render mode('DMs', s.dms, (v) => set('dms', v))}
	</div>

	<p class="note">A chat’s own setting, from its details or its menu in the list, comes first.</p>

	<p class="label mt-8 mb-2 px-1">Notify me about</p>
	<div class="settings-group">
		{@render toggle('Mentions of me', s.userMention, (on) => set('userMention', on), undefined, 'icon-[lucide--at-sign]')}
		{@render toggle('@room', s.roomMention, (on) => set('roomMention', on), undefined, 'icon-[lucide--megaphone]')}
		{@render toggle('Invites', s.invites, (on) => set('invites', on), undefined, 'icon-[lucide--mail]')}
		{@render toggle('Calls', s.calls, (on) => set('calls', on), undefined, 'icon-[lucide--phone]')}
	</div>

	<p class="label mt-8 mb-2 px-1">Keywords</p>
	<div class="settings-group">
		<form class="setting" onsubmit={addKeyword}>
			<span class="row-icon"><span class="icon-[lucide--plus] size-[18px]"></span></span>
			<input class="min-w-0 flex-1 bg-transparent text-[16px] outline-none placeholder:text-subtle" placeholder="Add a word that notifies you" bind:value={keyword} />
			<button class="btn-soft" disabled={!keyword.trim()}>Add</button>
		</form>
		{#if s.keywords.length}
			<div class="flex flex-wrap gap-1.5 px-4 py-3">
				{#each s.keywords as k (k)}
					<span class="flex h-7 items-center gap-1 rounded-full bg-raised pr-1 pl-3 text-sm">
						{k}
						<button class="grid size-5 place-items-center rounded-full text-subtle hover:bg-active hover:text-fg" aria-label="Remove {k}" onclick={() => removeKeyword(k)}><span class="icon-[lucide--x] size-3"></span></button>
					</span>
				{/each}
			</div>
		{/if}
	</div>
	<p class="note">These rules follow your account to every device you sign in on.</p>
{/if}

<p class="label mt-6 mb-2 px-1">This device</p>
<div class="settings-group">
	{@render toggle(
		native ? 'Notifications' : 'Desktop notifications',
		prefs.notifications && permission === 'granted',
		setDesktop,
		permission === 'denied' ? (native ? 'Turned off in iOS Settings' : 'Blocked in your browser’s site settings') : permission === 'unsupported' ? 'Not supported in this browser' : undefined
	)}
	<div class="setting">
		<label for="notification-sound">Sound</label>
		<Select
			id="notification-sound"
			value={prefs.sound}
			options={SOUNDS.map((s) => ({ value: s.id, label: s.name }))}
			onchange={(v: Sound) => {
				prefs.set('sound', v);
				playSound(v);
			}}
		/>
	</div>
</div>

<style>
	.note {
		padding: 8px 16px 0;
		font-size: 13px;
		line-height: 1.35;
		color: var(--color-subtle);
	}
</style>
