<script lang="ts">
	import { segmented } from '#lib/client/motion.ts';
	import type { IdentityReset } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { crypto, session, type AccountSettingsTab } from '#lib/client/state.svelte.ts';
	import { untrack } from 'svelte';
	import Avatar from './Avatar.svelte';
	import Empty from './Empty.svelte';
	import Toggle from './Toggle.svelte';
	import Sessions from './Sessions.svelte';
	import { unignoreUser } from '#lib/client/actions.ts';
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

	let { tab }: { tab: AccountSettingsTab } = $props();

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

	let emojiFailed = $state(false);
	function loadEmoji() {
		emojiFailed = false;
		emotes.load().catch(() => (emojiFailed = true));
	}
	$effect(() => {
		if (tab === 'emoji' && !untrack(() => emotes.user)) untrack(loadEmoji);
	});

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
		if (tab !== 'security') return;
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

{#snippet toggle(label: string, on: boolean, set: (on: boolean) => void, icon?: string)}
	<!-- The whole row flips the switch. -->
	<label class="setting cursor-pointer {icon ? 'iconed' : ''}">
		{#if icon}<span class="row-icon"><span class="{icon} size-[18px]"></span></span>{/if}
		<span class="flex-auto">{label}</span>
		<Toggle checked={on} onchange={set} {label} />
	</label>
{/snippet}

{#snippet copyable(value: string, mono: boolean)}
	<span class="flex min-w-0 items-center gap-1">
		<span class="truncate text-muted {mono ? 'font-mono text-[13px]' : ''}">{value}</span>
		<button class="icon-btn size-7" aria-label="Copy" onclick={() => copy(value)}><span class="icon-[lucide--copy] size-3.5"></span></button>
	</span>
{/snippet}

<section class="settings-embedded">
				{#if tab === 'account'}

					<!-- The profile as others see it: the banner when there is one, then picture and name. -->
					<div class="flex flex-col items-center text-center">
						{#if ext?.banner || busy === 'banner'}
							<button class="group relative -mb-12 block h-[120px] w-full overflow-hidden rounded-[22px] bg-sunken" aria-label="Change banner" onclick={() => bannerInput?.click()}>
								{#if ext?.banner}<MxcImage mxc={ext.banner} size={800} class="size-full object-cover" />{/if}
								{#if busy === 'banner'}<span class="absolute inset-0 grid place-items-center bg-black/30 text-white"><span class="icon-[lucide--loader-circle] size-5 animate-spin"></span></span>{/if}
							</button>
						{/if}
						<button class="me relative rounded-full p-1" aria-label="Change profile picture" onclick={() => avatarInput?.click()}>
							<Avatar mxc={me.avatarUrl} name={me.displayName ?? me.userId ?? '?'} id={me.userId} size={92} />
							<span class="absolute right-1 bottom-1 grid size-[30px] place-items-center rounded-full bg-fg text-main">
								<span class="{busy === 'avatar' ? 'icon-[lucide--loader-circle] animate-spin' : 'icon-[lucide--camera]'} size-3.5"></span>
							</span>
						</button>
						<p class="mt-2.5 max-w-full truncate text-[21px] font-semibold tracking-[-0.015em]" style="color:{ext?.color ? nameColor(me.userId ?? '', ext) : 'var(--color-fg)'}">{me.displayName ?? me.userId}</p>
						<p class="max-w-full truncate text-[14px] text-subtle">{me.userId}</p>
						{#if ext?.banner}
							<button class="pill" onclick={removeBanner}>Remove banner</button>
						{:else if busy !== 'banner'}
							<button class="pill" onclick={() => bannerInput?.click()}><span class="icon-[lucide--image] size-4"></span>Add a banner</button>
						{/if}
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

					<p class="label">Display name</p>
					<form
						class="flex items-center gap-2"
						onsubmit={(e) => {
							e.preventDefault();
							run('name', async () => {
								await sdk.setDisplayName(name.trim());
								editingName = false;
							}, 'Saved');
						}}
					>
						<input class="field box" aria-label="Display name" placeholder="Your name" bind:value={name} onfocus={() => (editingName = true)} />
						{#if name.trim() && name !== me.displayName}
							<button class="btn-primary animate-fade shrink-0" disabled={busy === 'name'}>Save</button>
						{/if}
					</form>

					<p class="label">Name colour</p>
					<div class="settings-group p-4 [&_.picker]:!justify-between">
						<ColorPicker
							label="Name colour"
							value={ext?.color ? (theme.palette.find((p) => legible(p.hex).on_dark === ext?.color?.onDark) ? `p:${theme.palette.find((p) => legible(p.hex).on_dark === ext?.color?.onDark)!.id}` : ext.color.onLight) : undefined}
							onpick={(v) => setColor(theme.resolve(v))}
						/>
					</div>
					<p class="footnote">How your name shows next to your messages, for people using apps that support it.</p>

					<p class="label">Session</p>
					<div class="settings-group">
						<div class="setting"><span>User ID</span>{@render copyable(me.userId ?? '', false)}</div>
						<div class="setting">
							<span>Homeserver</span>
							<span class="truncate text-subtle">{me.homeserver?.replace(/^https?:\/\/|\/$/g, '')}</span>
						</div>
						<div class="setting"><span>Device</span>{@render copyable(me.deviceId ?? '', true)}</div>
						{#if accountUrl}
							<a class="setting" href={accountUrl} target="_blank" rel="noopener"><span>Manage account</span><span class="icon-[lucide--arrow-up-right] size-4 text-subtle"></span></a>
						{/if}
					</div>
				{:else if tab === 'emoji'}
					{#if emotes.user}
						<PackEditor content={emotes.user.content} editable onsave={(c) => emotes.saveUser(c)} />
					{:else if emojiFailed}
						<Empty icon="icon-[lucide--circle-alert]" title="Couldn’t load your emoji" hint="Check your connection and try again.">
							<button class="btn-soft h-9 px-4 text-[13.5px]" onclick={loadEmoji}>Try again</button>
						</Empty>
					{:else}
						<div class="flex justify-center py-20 text-subtle"><span class="icon-[lucide--loader-circle] size-5 animate-spin"></span></div>
					{/if}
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
				{:else if tab === 'notifications'}
					<NotificationSettings />
				{:else if tab === 'sessions'}
					<Sessions />
				{:else if tab === 'keyboard'}
					<KeyboardSettings />
				{:else if tab === 'security'}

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

					<p class="footnote">Your recovery key unlocks your messages on a new device when you have no other one with you. Keep it somewhere safe.</p>

					<p class="label mt-6 mb-2 px-1">Privacy</p>
					<div class="settings-group">
						{@render toggle('Send read receipts', privacy.readReceipts !== false, (on) => setPrivacy({ readReceipts: on }), 'icon-[lucide--check-check]')}
						{@render toggle('Show when you’re typing', privacy.typing !== false, (on) => setPrivacy({ typing: on }), 'icon-[lucide--message-circle-more]')}
						{@render toggle('Show when you’re online', privacy.presence !== false, (on) => setPrivacy({ presence: on }), 'icon-[lucide--circle-dot]')}
						{@render toggle('Link previews', prefs.linkPreviews, (on) => prefs.set('linkPreviews', on), 'icon-[lucide--link]')}
						{#if prefs.linkPreviews}
							{@render toggle('In encrypted chats', prefs.linkPreviewsEncrypted, (on) => prefs.set('linkPreviewsEncrypted', on), 'icon-[lucide--lock-open]')}
						{/if}
					</div>

					<p class="footnote">Your server fetches the links it previews, so in encrypted chats it would see them.</p>
					{#if people.ignored.length}
						<p class="label">Ignored</p>
						<div class="settings-group">
						{#each people.ignored as userId (userId)}
							<div class="setting">
								<span class="min-w-0 truncate">{userId}</span>
								<button class="btn-soft" onclick={() => unignoreUser(userId)}>Unignore</button>
							</div>
						{/each}
						</div>
					{/if}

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

					<div class="settings-group">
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
						{@render toggle('Show deleted messages', prefs.showDeleted, (on) => prefs.set('showDeleted', on))}
					</div>

					<div class="settings-group mt-5">
						<div class="setting">
							<span class="min-w-0">
								<span class="block">Accent</span>
							</span>
							<ColorPicker label="Accent" value={theme.accent === 'theme' ? undefined : theme.accent} onpick={(v) => theme.setAccent(v ?? 'theme')} />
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

					<p class="label">Light</p>
					<div class="grid grid-cols-3 gap-3">
						{#each LIGHT_THEMES as t (t.id)}
							{@render themeCard(t, theme.light === t.id, () => theme.setLight(t.id))}
						{/each}
					</div>

					<p class="label">Dark</p>
					<div class="grid grid-cols-3 gap-3">
						{#each DARK_THEMES as t (t.id)}
							{@render themeCard(t, theme.dark === t.id, () => theme.setDark(t.id))}
						{/each}
					</div>
				{/if}
</section>

<style>
	.me {
		background: var(--color-sidebar);
	}
	:global(dialog) .me {
		background: var(--color-float);
	}
	.pill {
		display: inline-flex;
		height: 34px;
		align-items: center;
		gap: 6px;
		margin-top: 14px;
		padding: 0 14px;
		border-radius: 999px;
		background: var(--color-sunken);
		font-size: 13.5px;
		font-weight: 500;
		color: var(--color-muted);
	}
	.pill:hover {
		background: var(--color-active);
		color: var(--color-fg);
	}
	.box.field.field {
		height: 52px;
		border-radius: 22px;
		font-size: 16px;
	}
	.footnote {
		padding: 8px 16px 0;
		font-size: 13px;
		line-height: 1.35;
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
