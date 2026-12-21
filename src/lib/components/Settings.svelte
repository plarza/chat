<script lang="ts">
	import { fromAction } from 'svelte/attachments';
	import { segmented } from '#lib/client/motion.ts';
	import type { IdentityReset } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { crypto, session, privacy as syncedPrivacy, type AccountSettingsTab } from '#lib/client/state.svelte.ts';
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
	import { DARK_THEMES, LIGHT_THEMES, theme, type Mode } from '#lib/client/theme.svelte.ts';
	import ColorPicker from './ColorPicker.svelte';
	import { AVATAR_SIDE, BANNER_SIDE, forProfile } from '#lib/client/image.ts';
	import AppearancePreview from './AppearancePreview.svelte';
	import ReactionsEditor from './ReactionsEditor.svelte';
	import KeyboardSettings from './KeyboardSettings.svelte';

	let { tab, onback }: { tab: AccountSettingsTab; onback?: () => void } = $props();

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
	/** Your name colour as the picker's choice: the palette colour it was made from, if any. */
	const chosenColor = $derived.by(() => {
		const c = ext?.color;
		if (!c) return undefined;
		const p = theme.choices.find((p) => legible(p.hex).on_dark === c.onDark);
		return p ? `p:${p.id}` : c.onLight;
	});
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
	type Privacy = NonNullable<typeof syncedPrivacy.value>;
	let saving = $state.raw<Privacy>();
	const privacy = $derived(saving ?? syncedPrivacy.value);
	function setPrivacy(change: Partial<Privacy>) {
		if (!privacy) return;
		const next = { ...privacy, ...change };
		saving = next;
		void sdk.setAccountData({ type: PRIVACY, content: next }).catch((e) => {
			if (saving === next) toast(e.message, 'danger');
		}).finally(() => {
			if (saving === next) saving = undefined;
		});
	}

	const needsKey = $derived(c.recovery === 'incomplete' || (c.recovery === 'enabled' && c.verification === 'unverified'));
</script>

{#snippet status(text: string, tone: Tone)}
	<span class="text-[15px] font-medium {tone === 'good' ? 'text-success' : tone === 'warn' ? 'text-warning' : 'text-subtle'}">{text}</span>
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
					<!-- Your profile as others see it, edited in place: the banner, your picture over its
					     edge, then your name (type to change it) and your ID (tap to copy). -->
					{#if ext?.banner || busy === 'banner'}
						<div class="hero">
							<button class="banner" aria-label="Change banner" onclick={() => bannerInput?.click()}>
								{#if ext?.banner}<MxcImage mxc={ext.banner} size={800} class="size-full object-cover" />{/if}
								{#if busy === 'banner'}<span class="absolute inset-0 grid place-items-center bg-black/30 text-white"><span class="icon-[lucide--loader-circle] size-5 animate-spin"></span></span>{/if}
							</button>
							{#if onback}<button class="on-banner left-3" aria-label="Back" onclick={onback}><span class="icon-[lucide--chevron-left] size-5"></span></button>{/if}
							{#if ext?.banner}<button class="on-banner right-3" aria-label="Remove banner" onclick={removeBanner}><span class="icon-[lucide--trash-2] size-4"></span></button>{/if}
						</div>
					{:else}
						<!-- No banner: nothing stands in for one. Adding one sits where it would go. -->
						<div class="flex items-center justify-between">
							{#if onback}<button class="round" aria-label="Back" onclick={onback}><span class="icon-[lucide--chevron-left] size-5"></span></button>{:else}<span></span>{/if}
							<button class="soft-pill" onclick={() => bannerInput?.click()}><span class="icon-[lucide--image-plus] size-4"></span>Add banner</button>
						</div>
					{/if}
					<button class="me {ext?.banner || busy === 'banner' ? 'over' : ''}" aria-label="Change profile picture" onclick={() => avatarInput?.click()}>
						<Avatar mxc={me.avatarUrl} name={me.displayName ?? me.userId ?? '?'} id={me.userId} size={96} />
						<span class="cam"><span class="{busy === 'avatar' ? 'icon-[lucide--loader-circle] animate-spin' : 'icon-[lucide--camera]'} size-4"></span></span>
					</button>
					<input
						bind:this={avatarInput}
						type="file"
						accept="image/*"
						hidden
						onchange={(e) => {
							const file = e.currentTarget.files?.[0];
							if (file) run('avatar', async () => sdk.setAvatar(await forProfile(file, AVATAR_SIDE)), 'Picture updated');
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
									const url = await sdk.uploadMedia(await forProfile(file, BANNER_SIDE));
									await people.setExtended(me.userId!, BANNER_KEY, url);
								}, 'Banner updated');
							e.currentTarget.value = '';
						}}
					/>

					<form
						class="who"
						onsubmit={(e) => {
							e.preventDefault();
							editingName = false;
							(document.activeElement as HTMLElement | null)?.blur();
							run('name', () => sdk.setDisplayName(name.trim()), 'Saved');
						}}
					>
						<!-- As wide as the name, so the pencil sits just after it. -->
						<span class="fit" data-value={name || 'Your name'}>
							<input
								class="name"
								size={1}
								aria-label="Display name"
								placeholder="Your name"
								style:color={nameColor(ext)}
								bind:value={name}
								onfocus={() => (editingName = true)}
								onblur={() => (editingName = false)}
								enterkeyhint="done"
								autocomplete="nickname"
								spellcheck="false"
							/>
						</span>
						{#if name.trim() && name !== (me.displayName ?? '')}
							<button class="btn-primary animate-fade shrink-0" disabled={busy === 'name'}>Save</button>
						{:else}
							<span class="icon-[lucide--pencil] pointer-events-none size-4 shrink-0 text-subtle"></span>
						{/if}
					</form>
					<button class="handle pointer-coarse:min-h-[24px]" onclick={() => copy(me.userId ?? '')}>
						<span class="truncate">{me.userId}</span><span class="icon-[lucide--copy] size-3.5 shrink-0"></span>
					</button>

					<p class="label">Name colour</p>
					<div class="settings-group p-4">
						<ColorPicker label="Name colour" value={chosenColor} fallback="var(--color-fg)" onpick={(v) => setColor(theme.resolve(v))} />
					</div>

					<p class="label">Signed in</p>
					<div class="settings-group">
						<div class="setting">
							<span class="shrink-0">Server</span>
							<span class="truncate text-subtle">{me.homeserver?.replace(/^https?:\/\/|\/$/g, '')}</span>
						</div>
						<div class="setting"><span class="shrink-0">Device</span>{@render copyable(me.deviceId ?? '', false)}</div>
						{#if accountUrl}
							<a class="setting" href={accountUrl} target="_blank" rel="noopener"><span>Manage account</span><span class="icon-[lucide--arrow-up-right] size-4 text-subtle"></span></a>
						{/if}
					</div>
				{:else if tab === 'emoji'}
					<ReactionsEditor />
					<p class="label">Your emoji</p>
					{#if emotes.user}
						<PackEditor content={emotes.user.content} editable onsave={(c) => emotes.saveUser(c)} />
					{:else if emojiFailed}
						<Empty icon="icon-[lucide--circle-alert]" title="Couldn’t load your emoji">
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
								<!-- Never on screen: dots in the key's groups. Copy (or saving it) gives the key itself. -->
								<p class="mt-2 font-mono text-[13px] leading-relaxed break-all select-none" aria-label="Recovery key, hidden">{shownKey.replace(/\S/g, '•')}</p>
							</div>
						{/if}
					</div>

					<p class="footnote">Unlocks your old messages on a new device. Keep it safe.</p>

					<p class="label mt-6 mb-2 px-1">Privacy</p>
					<div class="settings-group">
						{#if privacy}
							{@render toggle('Send read receipts', privacy.readReceipts !== false, (on) => setPrivacy({ readReceipts: on }))}
							{@render toggle('Show when you’re typing', privacy.typing !== false, (on) => setPrivacy({ typing: on }))}
							{@render toggle('Show when you’re online', privacy.presence !== false, (on) => setPrivacy({ presence: on }))}
						{/if}
						{@render toggle('Link previews', prefs.linkPreviews, (on) => prefs.set('linkPreviews', on))}
						{#if prefs.linkPreviews}
							{@render toggle('In encrypted chats', prefs.linkPreviewsEncrypted, (on) => prefs.set('linkPreviewsEncrypted', on))}
						{/if}
					</div>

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
						{#if !reset}
							<button
								class="setting w-full text-left text-danger"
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
									})}>Reset identity</button
							>
						{:else}
						<div class="setting">
							<span class="min-w-0 flex-1">Reset identity</span>
							{#if reset.kind === 'oauth'}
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
						{/if}
					</div>
				{:else}
					<!-- What every choice below looks like, in place while you scroll through them. -->
					<div class="preview-dock"><AppearancePreview /></div>

					<div class="settings-group">
						<div class="setting">
							<span>Mode</span>
							<span class="flex rounded-full bg-raised p-0.5" {@attach fromAction(segmented)}>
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
							<span class="flex shrink-0 rounded-full bg-raised p-0.5" {@attach fromAction(segmented)}>
								{#each [['bubbles', 'Bubbles'], ['rows', 'Rows']] as const as [id, label] (id)}
									{const on = $derived((id === 'bubbles') === layout.bubbles)}
									<button
										class="h-8 rounded-full px-3.5 text-sm font-medium transition-colors {on ? 'bg-main text-fg shadow-[0_1px_2px_oklch(0_0_0/0.15)]' : 'text-muted hover:text-fg'}"
										aria-pressed={on}
										onclick={() => prefs.set('messageLayout', id)}>{label}</button
									>
								{/each}
							</span>
						</div>
					</div>

					{#snippet picker(title: string, value: string, fallback: string, pick: (v: string) => void)}
						<p class="label">{title}</p>
						<div class="settings-group p-4">
							<ColorPicker label={title} value={value === 'theme' ? undefined : value} {fallback} onpick={(v) => pick(v ?? 'theme')} />
						</div>
					{/snippet}
					{@render picker('Accent', theme.accent, 'light-dark(var(--l-accent), var(--d-accent))', (v) => theme.setAccent(v))}
					{#if layout.bubbles}
						{@render picker('Your bubbles', prefs.bubbleMine, 'var(--color-mine)', (v) => prefs.set('bubbleMine', v))}
						{@render picker('Everyone else’s', prefs.bubbleTheirs, 'var(--color-raised)', (v) => prefs.set('bubbleTheirs', v))}
					{/if}

					<!-- Each theme as itself: its background, a message to you and one from you. Names are in
					     the tooltip; the colours say which is which. -->
					{#snippet themeCard(t: { id: string; name: string; swatch: readonly string[] }, selected: boolean, pick: () => void)}
						{const [, , main, raised, , accent] = $derived(t.swatch)}
						<button
							class="theme-tile {selected ? 'selected' : ''}"
							style="background:{main}"
							aria-label={t.name}
							aria-pressed={selected}
							{@attach fromAction(tip, () => (t.name))}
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

					<div class="settings-group mt-6">
						{@render toggle('Show deleted messages', prefs.showDeleted, (on) => prefs.set('showDeleted', on))}
						{@render toggle('Show chat updates', prefs.showUpdates, (on) => prefs.set('showUpdates', on))}
					</div>
				{/if}
</section>

<style>
	/* Your banner, when you've set one. */
	.hero {
		position: relative;
	}
	.banner {
		position: relative;
		display: block;
		width: 100%;
		height: 156px;
		overflow: hidden;
		border-radius: 28px;
		background: var(--color-sunken);
	}
	.round,
	.soft-pill {
		display: inline-flex;
		height: 40px;
		min-width: 40px;
		align-items: center;
		justify-content: center;
		gap: 7px;
		border-radius: 999px;
		background: var(--color-sunken);
		color: var(--color-fg);
		font-size: 14px;
		font-weight: 600;
		transition: background-color 100ms, transform 120ms var(--ease-snap);
	}
	.soft-pill {
		padding: 0 16px 0 14px;
	}
	@media (hover: hover) {
		.round:hover,
		.soft-pill:hover {
			background: var(--color-active);
		}
	}
	.round:active,
	.soft-pill:active {
		transform: scale(0.95);
	}
	.on-banner {
		position: absolute;
		top: 12px;
		display: inline-flex;
		height: 36px;
		min-width: 36px;
		align-items: center;
		justify-content: center;
		gap: 6px;
		border-radius: 999px;
		background: rgb(0 0 0 / 0.3);
		color: white;
		font-size: 13.5px;
		font-weight: 600;
		backdrop-filter: blur(14px) saturate(1.4);
		-webkit-backdrop-filter: blur(14px) saturate(1.4);
		transition: background-color 120ms, transform 120ms var(--ease-snap);
	}
	@media (hover: hover) {
		.on-banner:hover {
			background: rgb(0 0 0 / 0.45);
		}
	}
	.on-banner:active,
	.me:active {
		transform: scale(0.95);
	}
	.me {
		position: relative;
		display: block;
		margin: 12px 0 0 10px;
		padding: 6px;
		border-radius: 999px;
		background: var(--color-sidebar);
		transition: transform 120ms var(--ease-snap);
	}
	/* Over the banner's bottom edge, cut out of it by a ring of the pane's own colour. */
	.me.over {
		margin-top: -56px;
	}
	:global(dialog) .me {
		background: var(--color-float);
	}
	.cam {
		position: absolute;
		right: 4px;
		bottom: 4px;
		display: grid;
		width: 34px;
		height: 34px;
		place-items: center;
		border-radius: 999px;
		background: var(--color-fg);
		color: var(--color-main);
		box-shadow: 0 0 0 4px var(--color-sidebar);
	}
	.who {
		display: flex;
		align-items: center;
		gap: 10px;
		margin-top: 8px;
		padding: 0 6px 0 16px;
		/* On the field's parent too: touch screens floor a field's text at 1em, against zooming in. */
		font-size: 28px;
	}
	/* A field as wide as its text: an invisible copy of the text sizes the cell the field fills. */
	.fit {
		display: inline-grid;
		min-width: 0;
		max-width: 100%;
	}
	.fit::after {
		content: attr(data-value) ' ';
		grid-area: 1 / 1;
		visibility: hidden;
		overflow: hidden;
		white-space: pre;
		font-weight: 700;
		letter-spacing: -0.03em;
		height: 0;
	}
	.who .name.name {
		grid-area: 1 / 1;
		width: 100%;
		min-width: 0;
		height: 40px;
		padding: 0;
		border: 0;
		border-radius: 0;
		background: transparent;
		box-shadow: none;
		font-size: 1em;
		font-weight: 700;
		letter-spacing: -0.03em;
		outline: none;
	}
	.who .name::placeholder {
		color: var(--color-subtle);
	}
	.handle {
		display: flex;
		max-width: 100%;
		align-items: center;
		gap: 6px;
		margin-top: 2px;
		padding: 0 16px;
		font-size: 15px;
		color: var(--color-subtle);
		transition: color 100ms;
	}
	@media (hover: hover) {
		.handle:hover {
			color: var(--color-fg);
		}
	}
	.footnote {
		padding: 8px 16px 0;
		font-size: 13px;
		line-height: 1.35;
		color: var(--color-subtle);
	}
	/* The preview stays at the top while the choices scroll under it. */
	.preview-dock {
		position: sticky;
		top: 0;
		z-index: 2;
		margin: 0 -16px 4px;
		padding: 4px 16px 16px;
		background: var(--pane-bg, var(--color-sidebar));
	}
	/* Choices pass under it softly rather than being cut off at its edge. */
	.preview-dock::after {
		content: '';
		position: absolute;
		top: 100%;
		right: 0;
		left: 0;
		height: 14px;
		background: linear-gradient(var(--pane-bg, var(--color-sidebar)), transparent);
		pointer-events: none;
	}
	:global(dialog) .preview-dock {
		--pane-bg: var(--color-float);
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
	@media (hover: hover) {
		.theme-tile:hover {
			box-shadow: inset 0 0 0 1px var(--color-line), 0 0 0 2px var(--pane-bg, var(--color-sidebar)), 0 0 0 4px var(--color-line-strong);
		}
	}
	.theme-tile.selected {
		box-shadow: inset 0 0 0 1px var(--color-line), 0 0 0 2px var(--pane-bg, var(--color-sidebar)), 0 0 0 4px var(--color-fg);
	}
</style>
