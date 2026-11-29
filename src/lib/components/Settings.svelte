<script lang="ts">
	import { segmented } from '#lib/client/motion.ts';
	import type { IdentityReset } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { crypto, session, ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import Dialog from './Dialog.svelte';
	import Toggle from './Toggle.svelte';
	import Sessions from './Sessions.svelte';
	import { signOut, unignoreUser } from '#lib/client/actions.ts';
	import { BANNER_KEY, COLOR_KEY, nameColor, people } from '#lib/client/people.svelte.ts';
	import MxcImage from './MxcImage.svelte';
	import NotificationSettings from './NotificationSettings.svelte';
	import PackEditor from './PackEditor.svelte';
	import { emotes } from '#lib/client/emotes.svelte.ts';
	import { layout, prefs } from '#lib/client/prefs.svelte.ts';
	import { tip } from '#lib/client/tooltip.ts';
	import { toast } from './Toast.svelte';
	import { confirmAction } from '#lib/client/feedback.svelte.ts';
	import { verifyDevice } from './Verification.svelte';
	import { DARK_THEMES, LIGHT_THEMES, onColor, theme, type Mode } from '#lib/client/theme.svelte.ts';
	import ColorPicker from './ColorPicker.svelte';
	import KeyboardSettings from './KeyboardSettings.svelte';

	type SettingsTab = 'account' | 'security' | 'sessions' | 'notifications' | 'appearance' | 'keyboard';
	let { embedded = false, show = [] }: { embedded?: boolean; show?: SettingsTab[] } = $props();

	const tabs = [
		{ id: 'account', label: 'Account', icon: 'icon-[lucide--circle-user]' },
		{ id: 'security', label: 'Security', icon: 'icon-[lucide--shield]' },
		{ id: 'sessions', label: 'Sessions', icon: 'icon-[lucide--monitor-smartphone]' },
		{ id: 'notifications', label: 'Notifications', icon: 'icon-[lucide--bell]' },
		{ id: 'appearance', label: 'Appearance', icon: 'icon-[lucide--palette]' },
		{ id: 'keyboard', label: 'Keyboard', icon: 'icon-[lucide--keyboard]' }
	] as const;

	const me = $derived(session.value);
	const c = $derived(crypto.value);

	let name = $state(session.value.displayName ?? '');
	let editingName = $state(false);
	let busy = $state<string>();
	let recoveryKey = $state('');
	let shownKey = $state<string>();
	let reset = $state<IdentityReset>();
	let resetPassword = $state('');
	let avatarInput = $state<HTMLInputElement>();

	$effect(() => {
		// Follow the profile when it changes elsewhere, unless the field is being edited.
		const n = me.displayName ?? '';
		if (!editingName) name = n;
	});

	async function run(label: string, fn: () => Promise<unknown>, done?: string) {
		busy = label;
		try {
			await fn();
			if (done) toast(done);
		} catch (e) {
			toast((e as Error).message, 'danger');
		} finally {
			busy = undefined;
		}
	}

	function copy(text: string) {
		void navigator.clipboard.writeText(text);
		toast('Copied');
	}

	// The OAuth account page, where the server has one (only with OAuth sign-in).
	let accountUrl = $state<string>();
	$effect(() => void sdk.accountUrl().then((u) => (accountUrl = u ?? undefined), () => {}));

	// Banner and name colour: extended profile fields.
	const ext = $derived(me.userId ? people.extended(me.userId) : undefined);
	let bannerInput = $state<HTMLInputElement>();

	/** One picked colour as the pair the profile stores: readable on dark and on light. */
	function legible(hex: string) {
		const n = parseInt(hex.slice(1), 16);
		const [r, g, b] = [(n >> 16) & 255, (n >> 8) & 255, n & 255];
		const mix = (t: number, to: number) => '#' + [r, g, b].map((c) => Math.round(c + (to - c) * t).toString(16).padStart(2, '0')).join('');
		const luma = (0.299 * r + 0.587 * g + 0.114 * b) / 255;
		return { on_dark: luma < 0.55 ? mix(0.45 - luma * 0.4, 255) : hex, on_light: luma > 0.45 ? mix((luma - 0.35) * 0.9, 0) : hex };
	}
	function setColor(hex: string | undefined) {
		run('color', () => people.setExtended(me.userId!, COLOR_KEY, hex ? legible(hex) : undefined));
	}
	function removeBanner() {
		run('banner', () => people.setExtended(me.userId!, BANNER_KEY, undefined), 'Banner removed');
	}

	type Tone = 'good' | 'warn' | 'off';
	const recoveryStatus = $derived(
		(
			{
				enabled: { text: 'On', tone: 'good' },
				incomplete: { text: 'Key needed', tone: 'warn' },
				disabled: { text: 'Off', tone: 'off' },
				unknown: undefined
			} as Record<string, { text: string; tone: Tone } | undefined>
		)[c.recovery]
	);
	// Privacy: stored in account data, read by the worker when it sends receipts and typing.
	const PRIVACY = 'network.aza.chat.privacy';
	let privacy = $state<{ readReceipts?: boolean; typing?: boolean; presence?: boolean }>({});
	$effect(() => {
		if (!(embedded ? show.includes('security') : ui.settings === 'security')) return;
		sdk.getAccountData(PRIVACY).then((d) => (privacy = (d as typeof privacy) ?? {})).catch(() => {});
		void people.loadIgnored();
	});
	function setPrivacy(change: typeof privacy) {
		privacy = { ...privacy, ...change };
		sdk.setAccountData({ type: PRIVACY, content: privacy })
			.then(() => {
				if ('presence' in change) return sdk.presenceRefresh();
			})
			.catch((e) => toast(e.message, 'danger'));
	}

	const needsKey = $derived(c.recovery === 'incomplete' || (c.recovery === 'enabled' && c.verification === 'unverified'));
</script>

{#snippet status(text: string, tone: Tone)}
	<span class="text-sm {tone === 'good' ? 'text-success' : tone === 'warn' ? 'text-warning' : 'text-muted'}">{text}</span>
{/snippet}

{#snippet toggle(label: string, on: boolean, set: (on: boolean) => void)}
	<!-- The whole row flips the switch. -->
	<label class="setting cursor-pointer">
		<span>{label}</span>
		<Toggle checked={on} onchange={set} {label} />
	</label>
{/snippet}

{#snippet copyable(value: string, mono: boolean)}
	<span class="flex min-w-0 items-center gap-1">
		<span class="truncate text-muted {mono ? 'font-mono text-[13px]' : ''}">{value}</span>
		<button class="icon-btn size-7" aria-label="Copy" onclick={() => copy(value)}><span class="icon-[lucide--copy] size-3.5"></span></button>
	</span>
{/snippet}

{#snippet body(tab: SettingsTab)}
				{#if tab === 'account'}
					<h2 class="text-lg font-semibold tracking-tight">Account</h2>

					<!-- The profile as others see it: banner, avatar, name. -->
					<div class="profile-card mt-6 overflow-hidden rounded-xl border border-line bg-float">
						<button class="group relative block h-28 w-full bg-raised" aria-label="Change banner" onclick={() => bannerInput?.click()}>
							{#if ext?.banner}<MxcImage mxc={ext.banner} size={800} class="size-full object-cover" />
							{:else if me.avatarUrl}
								<!-- No banner yet: your avatar, blurred out to fill it, like a contact poster. -->
								<span class="absolute inset-0 overflow-hidden"><MxcImage mxc={me.avatarUrl} size={96} class="size-full scale-150 object-cover opacity-80 blur-2xl saturate-150" /></span>
							{/if}
							{#if !ext?.banner && busy !== 'banner'}
								<span class="absolute top-2.5 right-2.5 flex h-7 items-center gap-1.5 rounded-full bg-black/35 px-2.5 text-[12px] font-medium text-white backdrop-blur-md transition-opacity group-hover:opacity-0"><span class="icon-[lucide--image-plus] size-3.5"></span>Add banner</span>
							{/if}
							<span class="absolute inset-0 grid place-items-center bg-black/40 text-sm font-medium text-white opacity-0 transition-opacity group-hover:opacity-100">
								{#if busy === 'banner'}<span class="icon-[lucide--loader-circle] size-5 animate-spin"></span>{:else}<span class="flex items-center gap-1.5"><span class="icon-[lucide--image] size-4"></span>{ext?.banner ? 'Change banner' : 'Add a banner'}</span>{/if}
							</span>
						</button>
						<div class="flex items-end gap-3 px-4 pb-4">
							<button class="group relative -mt-8 flex shrink-0 rounded-full ring-4 ring-float" aria-label="Change avatar" onclick={() => avatarInput?.click()}>
								<Avatar mxc={me.avatarUrl} name={me.displayName ?? me.userId ?? '?'} id={me.userId} size={72} />
								<span class="absolute inset-0 grid place-items-center rounded-full bg-black/45 text-white opacity-0 transition-opacity group-hover:opacity-100">
									{#if busy === 'avatar'}<span class="icon-[lucide--loader-circle] size-5 animate-spin"></span>{:else}<span class="icon-[lucide--camera] size-5"></span>{/if}
								</span>
							</button>
							<div class="min-w-0 flex-1 pb-0.5">
								<p class="truncate text-base font-semibold" style="color:{ext?.color ? nameColor(me.userId ?? '', ext) : 'var(--color-fg)'}">{me.displayName ?? me.userId}</p>
								<p class="truncate text-[13px] text-muted">{me.userId}</p>
							</div>
							{#if ext?.banner}
								<button class="btn-ghost h-8 px-2.5 text-[13px]" onclick={removeBanner}>Remove banner</button>
							{/if}
						</div>
					</div>
					<input
						bind:this={avatarInput}
						type="file"
						accept="image/*"
						hidden
						onchange={(e) => {
							const file = e.currentTarget.files?.[0];
							if (file) run('avatar', async () => sdk.setAvatar({ data: await file.arrayBuffer(), mimetype: file.type }), 'Avatar updated');
							e.currentTarget.value = '';
						}}
					/>
					<input
						bind:this={bannerInput}
						type="file"
						accept="image/*"
						hidden
						onchange={(e) => {
							const file = e.currentTarget.files?.[0];
							if (file)
								run('banner', async () => {
									const url = await sdk.uploadMedia({ data: await file.arrayBuffer(), mimetype: file.type });
									await people.setExtended(me.userId!, BANNER_KEY, url);
								}, 'Banner updated');
							e.currentTarget.value = '';
						}}
					/>

					<p class="label mt-6 mb-2 px-1">Profile</p>
					<div class="settings-group">
						<form
							class="setting"
							onsubmit={(e) => {
								e.preventDefault();
								run('name', async () => {
									await sdk.setDisplayName(name.trim());
									editingName = false;
								}, 'Saved');
							}}
						>
							<label for="display-name" class="shrink-0">Display name</label>
							<span class="flex min-w-0 items-center gap-2">
								<input id="display-name" class="field h-8 w-52 max-sm:w-full" bind:value={name} onfocus={() => (editingName = true)} />
								{#if name.trim() && name !== me.displayName}
									<button class="btn-primary animate-fade" disabled={busy === 'name'}>Save</button>
								{/if}
							</span>
						</form>
						<div class="setting">
							<span class="min-w-0">
								<span class="block whitespace-nowrap">Name colour</span>
							</span>
							<ColorPicker
								label="Name colour"
								value={ext?.color ? (theme.palette.find((p) => legible(p.hex).on_dark === ext?.color?.onDark) ? `p:${theme.palette.find((p) => legible(p.hex).on_dark === ext?.color?.onDark)!.id}` : ext.color.onLight) : undefined}
								onpick={(v) => setColor(theme.resolve(v))}
							/>
						</div>
						<div class="setting">
							<span>User ID</span>
							{@render copyable(me.userId ?? '', false)}
						</div>
					</div>

					<p class="label mt-6 mb-2 px-1">Emoji</p>
					<PackEditor content={emotes.user?.content ?? {}} editable onsave={(c) => emotes.saveUser(c)} />
					{#if emotes.global.length}
						<p class="label mt-6 mb-2 px-1">From rooms, in every room</p>
						<div class="settings-group">
							{#each emotes.global as p (p.id)}
								<div class="setting">
									<span class="min-w-0">
										<span class="block truncate">{p.name}</span>
										<span class="block truncate text-sm text-muted">{Object.keys(p.content.images ?? {}).length} images</span>
									</span>
									<button class="btn-ghost shrink-0" onclick={() => emotes.setEverywhere(p.roomId!, p.stateKey!, false)}>Remove</button>
								</div>
							{/each}
						</div>
					{/if}

					<p class="label mt-6 mb-2 px-1">Session</p>
					<div class="settings-group">
						<div class="setting">
							<span>Homeserver</span>
							<span class="truncate text-muted">{me.homeserver?.replace(/^https?:\/\/|\/$/g, '')}</span>
						</div>
						<div class="setting">
							<span>Device</span>
							{@render copyable(me.deviceId ?? '', true)}
						</div>
						{#if accountUrl}
							<div class="setting">
								<span>Account</span>
								<a class="btn-soft" href={accountUrl} target="_blank" rel="noopener">Manage<span class="icon-[lucide--arrow-up-right] size-3.5 text-subtle"></span></a>
							</div>
						{/if}
					</div>
				{:else if tab === 'notifications'}
					<NotificationSettings />
				{:else if tab === 'sessions'}
					<Sessions />
				{:else if tab === 'keyboard'}
					<KeyboardSettings />
				{:else if tab === 'security'}
					<h2 class="text-lg font-semibold tracking-tight">Security</h2>

					<p class="label mt-6 mb-2 px-1">This device</p>
					<div class="settings-group">
						<div class="setting">
							<span>Verification</span>
							<span class="flex items-center gap-2">
								{#if c.verification === 'verified'}
									{@render status('Verified', 'good')}
								{:else if c.verification === 'unverified'}
									{@render status('Not verified', 'warn')}
									<button class="btn-primary" disabled={!!busy || c.hasOtherDevices === false} onclick={() => run('verify', verifyDevice)}>Verify</button>
								{/if}
							</span>
						</div>
					</div>

					<p class="label mt-6 mb-2 px-1">Recovery</p>
					<div class="settings-group">
						<div class="setting">
							<span>Key backup</span>
							<span class="flex items-center gap-2">
								{#if c.enabling}
									<span class="text-[13px] text-muted tabular-nums">{c.enabling.total ? `${c.enabling.done}/${c.enabling.total}` : ''}</span>
									<span class="icon-[lucide--loader-circle] size-4 animate-spin text-subtle"></span>
								{:else if recoveryStatus}
									{@render status(recoveryStatus.text, recoveryStatus.tone)}
								{/if}
								{#if c.recovery === 'disabled'}
									<button class="btn-primary" disabled={!!busy} onclick={() => run('enable', async () => (shownKey = await sdk.enableRecovery()))}>Set up</button>
								{:else if c.recovery === 'enabled' && !needsKey}
									<button class="btn-soft" disabled={!!busy} onclick={() => run('rotate', async () => (shownKey = await sdk.resetRecoveryKey()))}>New key</button>
								{/if}
							</span>
						</div>
						{#if needsKey}
							<form
								class="setting"
								onsubmit={(e) => {
									e.preventDefault();
									run('recover', async () => {
										await sdk.recover(recoveryKey);
										recoveryKey = '';
									}, 'Restored');
								}}
							>
								<input class="field h-8 font-mono text-[13px]" type="password" placeholder="Recovery key" bind:value={recoveryKey} autocomplete="off" spellcheck="false" />
								<button class="btn-primary" disabled={busy === 'recover' || !recoveryKey.trim()}>
									{#if busy === 'recover'}<span class="icon-[lucide--loader-circle] size-3.5 animate-spin"></span>{/if}Restore
								</button>
							</form>
						{/if}
						{#if shownKey}
							<div class="animate-fade bg-sunken px-4 py-3.5">
								<div class="flex items-center justify-between gap-3">
									<span class="text-[13px] font-medium">New recovery key</span>
									<span class="flex gap-1">
										<button class="btn-soft h-7 px-2.5" onclick={() => copy(shownKey!)}><span class="icon-[lucide--copy] size-3.5"></span>Copy</button>
										<button class="icon-btn size-7" aria-label="Done" onclick={() => (shownKey = undefined)}><span class="icon-[lucide--x] size-3.5"></span></button>
									</span>
								</div>
								<p class="mt-2 font-mono text-[13px] leading-relaxed break-all select-all">{shownKey}</p>
							</div>
						{/if}
					</div>

					<p class="label mt-6 mb-2 px-1">Privacy</p>
					<div class="settings-group">
						{@render toggle('Send read receipts', privacy.readReceipts !== false, (on) => setPrivacy({ readReceipts: on }))}
						{@render toggle('Show when you’re typing', privacy.typing !== false, (on) => setPrivacy({ typing: on }))}
						{@render toggle('Show when you’re online', privacy.presence !== false, (on) => setPrivacy({ presence: on }))}
						{@render toggle('Link previews', prefs.linkPreviews, (on) => prefs.set('linkPreviews', on))}
						{#if prefs.linkPreviews}
							{@render toggle('Link previews in encrypted rooms', prefs.linkPreviewsEncrypted, (on) => prefs.set('linkPreviewsEncrypted', on))}
						{/if}
						{#each people.ignored as userId (userId)}
							<div class="setting">
								<span class="min-w-0 truncate">Ignoring <span class="text-muted">{userId}</span></span>
								<button class="btn-soft" onclick={() => unignoreUser(userId)}>Unignore</button>
							</div>
						{/each}
					</div>

					<p class="label mt-6 mb-2 px-1">Identity</p>
					<div class="settings-group">
						<div class="setting">
							<span class="min-w-0 flex-1">
								<span class="block">Reset identity</span>
							</span>
							{#if !reset}
								<button
									class="btn-danger"
									disabled={!!busy}
									onclick={async () =>
										(await confirmAction({
											title: 'Reset your identity?',
											body: 'Your account gets new encryption keys. Your other sessions will need verifying again, and messages that aren’t in key backup can’t be read anymore. Do this only if you’ve lost every device and your recovery key.',
											action: 'Reset identity'
										})) &&
										run('reset', async () => {
											reset = await sdk.resetIdentity();
											if (!reset) toast('Identity reset');
										})}>Reset</button
								>
							{:else if reset.kind === 'oauth'}
								<span class="flex gap-1.5">
									<button class="btn-ghost" onclick={() => (sdk.cancelIdentityReset(), (reset = undefined))}>Cancel</button>
									<a class="btn-soft" href={reset.approvalUrl} target="_blank" rel="noopener">Approve<span class="icon-[lucide--arrow-up-right] size-3.5 text-subtle"></span></a>
									<button
										class="btn-danger-solid"
										disabled={!!busy}
										onclick={() =>
											run('reset', async () => {
												await sdk.confirmIdentityReset({});
												reset = undefined;
											}, 'Identity reset')}
									>
										{#if busy === 'reset'}<span class="icon-[lucide--loader-circle] size-3.5 animate-spin"></span>{/if}Confirm
									</button>
								</span>
							{:else}
								<form
									class="flex gap-1.5"
									onsubmit={(e) => {
										e.preventDefault();
										run('reset', async () => {
											await sdk.confirmIdentityReset({ password: resetPassword });
											reset = undefined;
											resetPassword = '';
										}, 'Identity reset');
									}}
								>
									<input class="field h-8 w-44" type="password" placeholder="Password" bind:value={resetPassword} autocomplete="current-password" />
									<button class="btn-danger-solid" disabled={!!busy || !resetPassword}>Confirm</button>
								</form>
							{/if}
						</div>
					</div>
				{:else}
					<h2 class="text-lg font-semibold tracking-tight">Appearance</h2>

					<div class="settings-group mt-5">
						<div class="setting">
							<span>Mode</span>
							<span class="flex rounded-full bg-raised p-0.5" use:segmented>
								{#each [['system', 'System'], ['light', 'Light'], ['dark', 'Dark']] as const as [id, label] (id)}
									<button
										class="h-8 rounded-full px-3.5 text-sm font-medium transition-colors {theme.mode === id ? 'bg-main text-fg shadow-[0_1px_2px_oklch(0_0_0/0.15)]' : 'text-muted hover:text-fg'}"
										aria-pressed={theme.mode === id}
										onclick={() => theme.setMode(id as Mode)}>{label}</button
									>
								{/each}
							</span>
						</div>
						<div class="setting">
							<span class="min-w-0">
								<span class="block">Accent</span>
							</span>
							<ColorPicker label="Accent" value={theme.accent === 'theme' ? undefined : theme.accent} onpick={(v) => theme.setAccent(v ?? 'theme')} />
						</div>
						<div class="setting">
							<span>Messages</span>
							<span class="flex shrink-0 rounded-full bg-raised p-0.5" use:segmented>
								{#each [['bubbles', 'Bubbles'], ['rows', 'Rows']] as const as [id, label] (id)}
									{@const on = (id === 'bubbles') === layout.bubbles}
									<button
										class="h-8 rounded-full px-3.5 text-sm font-medium transition-colors {on ? 'bg-main text-fg shadow-[0_1px_2px_oklch(0_0_0/0.15)]' : 'text-muted hover:text-fg'}"
										aria-pressed={on}
										onclick={() => prefs.set('messageLayout', id)}>{label}</button
									>
								{/each}
							</span>
						</div>
						{#if layout.bubbles}
							<div class="setting">
								<span class="min-w-0">
									<span class="block">Your bubbles</span>
								</span>
								<ColorPicker
									label="Your bubbles"
									look={(c) => ({ bg: c, fg: onColor(c, 3) })}
									value={prefs.bubbleMine === 'theme' ? undefined : prefs.bubbleMine}
									onpick={(v) => prefs.set('bubbleMine', v ?? 'theme')}
								/>
							</div>
							<div class="setting">
								<span class="min-w-0">
									<span class="block">Everyone else’s</span>
								</span>
								<ColorPicker
									label="Everyone else’s bubbles"
									look={(c) => ({ bg: `color-mix(in oklab, ${c} 18%, var(--color-main))`, fg: 'var(--color-fg)' })}
									value={prefs.bubbleTheirs === 'theme' ? undefined : prefs.bubbleTheirs}
									onpick={(v) => prefs.set('bubbleTheirs', v ?? 'theme')}
								/>
							</div>
						{/if}
					</div>

					<!-- Each theme as itself: its background, a message to you and one from you. Names are in
					     the tooltip; the colours say which is which. -->
					{#snippet themeCard(t: { id: string; name: string; swatch: readonly string[] }, selected: boolean, pick: () => void)}
						{@const [, , main, raised, , accent] = t.swatch}
						<button
							class="theme-tile {selected ? 'selected' : ''}"
							style="background:{main}"
							aria-label={t.name}
							aria-pressed={selected}
							use:tip={t.name}
							onclick={pick}
						>
							<span class="h-[18%] w-[64%] rounded-full" style="background:{raised}"></span>
							<span class="h-[18%] w-[48%] self-end rounded-full" style="background:{accent}"></span>
						</button>
					{/snippet}

					<p class="theme-label">Light</p>
					<div class="grid grid-cols-3 gap-3">
						{#each LIGHT_THEMES as t (t.id)}
							{@render themeCard(t, theme.light === t.id, () => theme.setLight(t.id))}
						{/each}
					</div>

					<p class="theme-label">Dark</p>
					<div class="grid grid-cols-3 gap-3">
						{#each DARK_THEMES as t (t.id)}
							{@render themeCard(t, theme.dark === t.id, () => theme.setDark(t.id))}
						{/each}
					</div>
				{/if}
{/snippet}

{#if embedded}
	<!-- In the right sidebar: the chosen sections stacked, without the dialog's own nav. -->
	{#each show as t (t)}<section class="settings-embedded">{@render body(t)}</section>{/each}
{:else}
<Dialog onclose={() => (ui.settings = false)} width={820}>
	<div class="-m-5 flex h-[min(680px,calc(100dvh-64px))] max-md:h-[calc(100dvh-env(safe-area-inset-top)-env(safe-area-inset-bottom)-8px-var(--keyboard,0px))] max-sm:flex-col">
		<nav class="flex shrink-0 gap-1 border-line bg-sidebar p-2.5 max-sm:border-b sm:w-[200px] sm:flex-col sm:border-r max-sm:overflow-x-auto max-sm:[scrollbar-width:none] max-sm:[&>*]:shrink-0">
			<p class="label px-2 pt-2 pb-2 max-sm:hidden">Settings</p>
			{#each tabs as t (t.id)}
				<!-- Keyboard shortcuts are for a keyboard: not listed on a phone. -->
				<button class="row h-9 rounded-full px-3 max-sm:h-10 {t.id === 'keyboard' ? 'pointer-coarse:max-sm:hidden' : ''}" aria-current={ui.settings === t.id ? 'page' : undefined} onclick={() => (ui.settings = t.id)}>
					<span class="{t.icon} size-4"></span>{t.label}
				</button>
			{/each}
			<span class="flex-1"></span>
			<button class="row h-9 rounded-full px-3 hover:text-danger max-sm:h-10" onclick={signOut}>
				<span class="icon-[lucide--log-out] size-4"></span>Sign out
			</button>
		</nav>

		<div class="relative min-w-0 flex-1 overflow-y-auto">
			<button class="icon-btn absolute top-3 right-3" aria-label="Close" onclick={() => (ui.settings = false)}><span class="icon-[lucide--x] size-[18px]"></span></button>

			<div class="mx-auto max-w-[540px] px-7 pt-7 pb-10 max-sm:px-4 max-sm:pt-5">
				{@render body(ui.settings || 'account')}
			</div>
		</div>
	</div>
</Dialog>
{/if}

<style>
	.theme-label {
		margin: 24px 0 10px;
		font-size: 13px;
		font-weight: 600;
		color: var(--color-subtle);
	}
	.theme-tile {
		display: flex;
		aspect-ratio: 4 / 3;
		flex-direction: column;
		justify-content: center;
		gap: 9%;
		padding: 0 12%;
		border-radius: 16px;
		box-shadow: inset 0 0 0 1px var(--color-line);
		transition: box-shadow 120ms;
	}
	.theme-tile:hover {
		box-shadow: inset 0 0 0 1px var(--color-line), 0 0 0 2px var(--color-float), 0 0 0 4px var(--color-line-strong);
	}
	.theme-tile.selected {
		box-shadow: inset 0 0 0 1px var(--color-line), 0 0 0 2px var(--color-float), 0 0 0 4px var(--color-fg);
	}
</style>
