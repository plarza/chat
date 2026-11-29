<script lang="ts">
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
	import { layout, MINE, prefs, THEIRS } from '#lib/client/prefs.svelte.ts';
	import { tip } from '#lib/client/tooltip.ts';
	import { toast } from './Toast.svelte';
	import { confirmAction } from '#lib/client/feedback.svelte.ts';
	import { verifyDevice } from './Verification.svelte';
	import { ACCENTS, DARK_THEMES, LIGHT_THEMES, theme, type Mode } from '#lib/client/theme.svelte.ts';

	type SettingsTab = 'account' | 'security' | 'sessions' | 'notifications' | 'emoji' | 'appearance';
	let { embedded = false, show = [] }: { embedded?: boolean; show?: SettingsTab[] } = $props();

	const tabs = [
		{ id: 'account', label: 'Account', icon: 'icon-[lucide--circle-user]' },
		{ id: 'security', label: 'Security', icon: 'icon-[lucide--shield]' },
		{ id: 'sessions', label: 'Sessions', icon: 'icon-[lucide--monitor-smartphone]' },
		{ id: 'notifications', label: 'Notifications', icon: 'icon-[lucide--bell]' },
		{ id: 'emoji', label: 'Emoji', icon: 'icon-[lucide--smile-plus]' },
		{ id: 'appearance', label: 'Appearance', icon: 'icon-[lucide--palette]' }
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
	const SWATCHES = ['#e5484d', '#f76b15', '#ffc53d', '#30a46c', '#12a594', '#0090ff', '#6e56cf', '#d6409f'];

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
	let privacy = $state<{ readReceipts?: boolean; typing?: boolean }>({});
	$effect(() => {
		if (!(embedded ? show.includes('security') : ui.settings === 'security')) return;
		sdk.getAccountData(PRIVACY).then((d) => (privacy = (d as typeof privacy) ?? {})).catch(() => {});
		void people.loadIgnored();
	});
	function setPrivacy(change: typeof privacy) {
		privacy = { ...privacy, ...change };
		sdk.setAccountData({ type: PRIVACY, content: privacy }).catch((e) => toast(e.message, 'danger'));
	}

	const needsKey = $derived(c.recovery === 'incomplete' || (c.recovery === 'enabled' && c.verification === 'unverified'));
</script>

{#snippet status(text: string, tone: Tone)}
	<span class="text-sm {tone === 'good' ? 'text-success' : tone === 'warn' ? 'text-warning' : 'text-muted'}">{text}</span>
{/snippet}

{#snippet toggle(label: string, on: boolean, set: (on: boolean) => void)}
	<div class="setting">
		<span>{label}</span>
		<Toggle checked={on} onchange={set} {label} />
	</div>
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
							{#if ext?.banner}<MxcImage mxc={ext.banner} size={800} class="size-full object-cover" />{/if}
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
							<span class="shrink-0 whitespace-nowrap">Name colour</span>
							<span class="flex flex-wrap items-center gap-1.5">
								{#each SWATCHES as c (c)}
									<button
										class="size-6 rounded-full ring-offset-2 ring-offset-main transition-transform hover:scale-110 {ext?.color?.onDark === legible(c).on_dark ? 'ring-2 ring-fg' : ''}"
										style="background:{c}"
										aria-label="Use {c}"
										onclick={() => setColor(c)}
									></button>
								{/each}
								<label class="relative grid size-6 cursor-pointer place-items-center rounded-full border border-dashed border-line-strong text-subtle hover:text-fg" aria-label="Custom colour">
									<span class="icon-[lucide--plus] size-3.5"></span>
									<input type="color" class="absolute inset-0 cursor-pointer opacity-0" onchange={(e) => setColor(e.currentTarget.value)} />
								</label>
								{#if ext?.color}
									<button class="ml-1 text-[13px] text-muted hover:text-fg" onclick={() => setColor(undefined)}>Reset</button>
								{/if}
							</span>
						</div>
						<div class="setting">
							<span>User ID</span>
							{@render copyable(me.userId ?? '', false)}
						</div>
					</div>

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
				{:else if tab === 'emoji'}
					<h2 class="text-lg font-semibold tracking-tight">Emoji</h2>
					<p class="label mt-6 mb-2 px-1">Your emoji and stickers</p>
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
				{:else if tab === 'notifications'}
					<NotificationSettings />
				{:else if tab === 'sessions'}
					<Sessions />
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
								<span class="block text-[13px] text-subtle">Only if you’ve lost every device and your recovery key</span>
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
							<span class="flex rounded-lg bg-raised p-0.5">
								{#each [['system', 'System'], ['light', 'Light'], ['dark', 'Dark']] as const as [id, label] (id)}
									<button
										class="h-8 rounded-md px-3.5 text-sm font-medium transition-colors {theme.mode === id ? 'bg-main text-fg shadow-[0_1px_2px_oklch(0_0_0/0.15)]' : 'text-muted hover:text-fg'}"
										onclick={() => theme.setMode(id as Mode)}>{label}</button
									>
								{/each}
							</span>
						</div>
						<div class="setting">
							<span>Accent</span>
							<!-- Two even rows: half the swatches (and the custom one) in each. -->
							<span class="grid shrink-0 gap-2" style="grid-template-columns: repeat({Math.ceil((ACCENTS.length + 1 + (theme.light !== 'default' || theme.dark !== 'default' || theme.accent === 'theme' ? 1 : 0)) / 2)}, 28px)">
								{#each ACCENTS as a (a.id)}
									<button
										class="size-7 rounded-full transition-shadow {theme.accent === a.id ? 'shadow-[0_0_0_2px_var(--color-main),0_0_0_4px_var(--color-fg)]' : 'hover:shadow-[0_0_0_2px_var(--color-main),0_0_0_4px_var(--color-line-strong)]'}"
										style="background:{a.id}"
										use:tip={a.name}
										aria-label={a.name}
										aria-pressed={theme.accent === a.id}
										onclick={() => theme.setAccent(a.id)}
									></button>
								{/each}
								<label
									class="relative grid size-7 cursor-pointer place-items-center overflow-hidden rounded-full {ACCENTS.some((a) => a.id === theme.accent) || theme.accent === 'theme' ? 'bg-[conic-gradient(#ff375f,#ff9f0a,#34c759,#0a84ff,#af52de,#ff375f)]' : 'shadow-[0_0_0_2px_var(--color-main),0_0_0_4px_var(--color-fg)]'}"
									style={ACCENTS.some((a) => a.id === theme.accent) || theme.accent === 'theme' ? '' : `background:${theme.accent}`}
									use:tip={'Custom'}
								>
									<input type="color" class="absolute inset-0 cursor-pointer opacity-0" value={/^#/.test(theme.accent) ? theme.accent : '#5865f2'} oninput={(e) => theme.setAccent(e.currentTarget.value)} aria-label="Custom accent" />
								</label>
								{#if theme.light !== 'default' || theme.dark !== 'default' || theme.accent === 'theme'}
								<button
									class="grid size-7 place-items-center rounded-full text-white transition-shadow {theme.accent === 'theme' ? 'shadow-[0_0_0_2px_var(--color-main),0_0_0_4px_var(--color-fg)]' : 'hover:shadow-[0_0_0_2px_var(--color-main),0_0_0_4px_var(--color-line-strong)]'}"
									style="background:linear-gradient(135deg, var(--l-accent) 50%, var(--d-accent) 50%)"
									use:tip={'The theme’s own'}
									aria-label="The theme’s own"
									aria-pressed={theme.accent === 'theme'}
									onclick={() => theme.setAccent('theme')}><span class="icon-[lucide--palette] size-3.5"></span></button
								>
								{/if}
							</span>
						</div>
						<div class="setting">
							<span class="min-w-0 flex-1">
								<span class="block">Messages</span>
								<span class="block text-[13px] text-subtle">Bubbles, like texting, or rows, like a chat room</span>
							</span>
							<span class="flex shrink-0 rounded-lg bg-raised p-0.5">
								{#each [['bubbles', 'Bubbles'], ['rows', 'Rows']] as const as [id, label] (id)}
									{@const on = (id === 'bubbles') === layout.bubbles}
									<button
										class="h-8 rounded-md px-3.5 text-sm font-medium transition-colors {on ? 'bg-main text-fg shadow-[0_1px_2px_oklch(0_0_0/0.15)]' : 'text-muted hover:text-fg'}"
										onclick={() => prefs.set('messageLayout', id)}>{label}</button
									>
								{/each}
							</span>
						</div>
						{#if layout.bubbles}
							{#snippet bubbleSwatches(list: readonly { id: string; name: string; bg: string; fg: string }[], current: string, pick: (id: string) => void)}
								<span class="grid shrink-0 gap-2" style="grid-template-columns: repeat({Math.ceil(list.length / 2)}, 28px)">
									{#each list as b (b.id)}
										<button
											class="grid size-7 place-items-center rounded-full text-[10px] font-semibold transition-shadow {current === b.id ? 'shadow-[0_0_0_2px_var(--color-main),0_0_0_4px_var(--color-fg)]' : 'hover:shadow-[0_0_0_2px_var(--color-main),0_0_0_4px_var(--color-line-strong)]'} {b.id === 'outline' ? 'shadow-[inset_0_0_0_1.5px_var(--color-line-strong)]' : ''}"
											style="background:{b.bg};color:{b.fg}"
											use:tip={b.name}
											aria-label={b.name}
											aria-pressed={current === b.id}
											onclick={() => pick(b.id)}>Aa</button
										>
									{/each}
								</span>
							{/snippet}
							<div class="setting">
								<span>Your bubbles</span>
								{@render bubbleSwatches(MINE, prefs.bubbleMine, (id) => prefs.set('bubbleMine', id))}
							</div>
							<div class="setting">
								<span>Everyone else’s</span>
								{@render bubbleSwatches(THEIRS, prefs.bubbleTheirs, (id) => prefs.set('bubbleTheirs', id))}
							</div>
						{/if}
					</div>

					{#snippet themeCard(t: { id: string; name: string; swatch: readonly string[] }, selected: boolean, pick: () => void)}
						{@const [rail, side, main, raised, fg, accent] = t.swatch}
						<button class="group text-left" aria-pressed={selected} onclick={pick}>
							<span class="block overflow-hidden rounded-xl border border-line transition-shadow {selected ? 'shadow-[0_0_0_2px_var(--color-float),0_0_0_4px_var(--color-fg)]' : 'group-hover:shadow-[0_0_0_2px_var(--color-float),0_0_0_4px_var(--color-line-strong)]'}">
								<span class="flex aspect-[16/10]" style="background:{main}">
									<span class="flex w-[32%] flex-col gap-1.5 p-2" style="background:{side}">
										<span class="mb-0.5 flex gap-1"><span class="size-2 rounded-[3px]" style="background:{fg}"></span><span class="size-2 rounded-[3px] opacity-30" style="background:{fg}"></span><span class="size-2 rounded-[3px] opacity-30" style="background:{fg}"></span></span>
										<span class="h-1.5 w-3/4 rounded-full opacity-60" style="background:{fg}"></span>
										<span class="h-1.5 w-full rounded-full" style="background:{raised}"></span>
										<span class="h-1.5 w-2/3 rounded-full opacity-35" style="background:{fg}"></span>
									</span>
									<span class="flex flex-1 flex-col justify-end gap-1.5 p-2.5">
										<span class="h-1.5 w-1/2 rounded-full opacity-40" style="background:{fg}"></span>
										<span class="h-1.5 w-3/4 rounded-full opacity-25" style="background:{fg}"></span>
										<span class="mt-1 h-3 w-full rounded" style="background:{raised}"><span class="ml-auto block h-full w-3 rounded" style="background:{accent}"></span></span>
									</span>
								</span>
							</span>
							<span class="mt-2 block px-0.5 text-sm {selected ? 'font-medium text-fg' : 'text-muted'}">{t.name}</span>
						</button>
					{/snippet}

					<p class="label mt-6 mb-2 px-1">Light theme</p>
					<div class="grid grid-cols-3 gap-3">
						{#each LIGHT_THEMES as t (t.id)}
							{@render themeCard(t, theme.light === t.id, () => theme.setLight(t.id))}
						{/each}
					</div>

					<p class="label mt-6 mb-2 px-1">Dark theme</p>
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
		<nav class="flex shrink-0 gap-0.5 border-line bg-sidebar p-2.5 max-sm:border-b sm:w-[200px] sm:flex-col sm:border-r max-sm:overflow-x-auto max-sm:[scrollbar-width:none] max-sm:[&>*]:shrink-0">
			<p class="label px-2 pt-2 pb-2 max-sm:hidden">Settings</p>
			{#each tabs as t (t.id)}
				<button class="row h-8" aria-current={ui.settings === t.id ? 'page' : undefined} onclick={() => (ui.settings = t.id)}>
					<span class="{t.icon} size-4"></span>{t.label}
				</button>
			{/each}
			<span class="flex-1"></span>
			<button class="row h-8 hover:text-danger" onclick={signOut}>
				<span class="icon-[lucide--log-out] size-4"></span>Sign out
			</button>
		</nav>

		<div class="relative min-w-0 flex-1 overflow-y-auto">
			<button class="icon-btn absolute top-3 right-3" aria-label="Close" onclick={() => (ui.settings = false)}><span class="icon-[lucide--x] size-[18px]"></span></button>

			<div class="mx-auto max-w-[540px] px-7 pt-7 pb-10">
				{@render body(ui.settings || 'account')}
			</div>
		</div>
	</div>
</Dialog>
{/if}
