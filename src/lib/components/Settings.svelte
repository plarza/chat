<script lang="ts">
	import type { IdentityReset } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { crypto, session, ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import Dialog from './Dialog.svelte';
	import Toggle from './Toggle.svelte';
	import Sessions from './Sessions.svelte';
	import NotificationSettings from './NotificationSettings.svelte';
	import PackEditor from './PackEditor.svelte';
	import { emotes } from '#lib/client/emotes.svelte.ts';
	import { prefs } from '#lib/client/prefs.svelte.ts';
	import { toast } from './Toast.svelte';
	import { verifyDevice } from './Verification.svelte';
	import { DARK_THEMES, LIGHT_THEMES, theme, type Mode } from '#lib/client/theme.svelte.ts';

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

	async function manageAccount() {
		const url = await sdk.accountUrl().catch(() => undefined);
		if (url) window.open(url, '_blank', 'noopener');
		else toast('Not available on this server', 'danger');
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
	let ignored = $state<string[]>([]);
	const loadIgnored = () => sdk.ignoredUsers().then((l) => (ignored = l)).catch(() => {});
	$effect(() => {
		if (ui.settings !== 'security') return;
		sdk.getAccountData(PRIVACY).then((d) => (privacy = (d as typeof privacy) ?? {})).catch(() => {});
		void loadIgnored();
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

<Dialog onclose={() => (ui.settings = false)} width={820}>
	<div class="-m-5 flex h-[min(620px,calc(100dvh-32px))] max-sm:flex-col">
		<nav class="flex shrink-0 gap-0.5 border-line bg-sidebar p-2.5 max-sm:border-b sm:w-[200px] sm:flex-col sm:border-r">
			<p class="label px-2 pt-2 pb-2 max-sm:hidden">Settings</p>
			{#each tabs as t (t.id)}
				<button class="row h-8" aria-current={ui.settings === t.id ? 'page' : undefined} onclick={() => (ui.settings = t.id)}>
					<span class="{t.icon} size-4"></span>{t.label}
				</button>
			{/each}
			<span class="flex-1"></span>
			<button class="row h-8 hover:text-danger" onclick={() => sdk.logout()}>
				<span class="icon-[lucide--log-out] size-4"></span>Sign out
			</button>
		</nav>

		<div class="relative min-w-0 flex-1 overflow-y-auto">
			<button class="icon-btn absolute top-3 right-3" aria-label="Close" onclick={() => (ui.settings = false)}><span class="icon-[lucide--x] size-[18px]"></span></button>

			<div class="mx-auto max-w-[540px] px-7 pt-7 pb-10">
				{#if ui.settings === 'account'}
					<h2 class="text-lg font-semibold tracking-tight">Account</h2>

					<div class="mt-6 flex items-center gap-4">
						<button class="group relative rounded-full" aria-label="Change avatar" onclick={() => avatarInput?.click()}>
							<Avatar mxc={me.avatarUrl} name={me.displayName ?? me.userId ?? '?'} id={me.userId} size={56} />
							<span class="absolute inset-0 grid place-items-center rounded-full bg-black/45 text-white opacity-0 transition-opacity group-hover:opacity-100">
								{#if busy === 'avatar'}<span class="icon-[lucide--loader-circle] size-5 animate-spin"></span>{:else}<span class="icon-[lucide--camera] size-5"></span>{/if}
							</span>
						</button>
						<input
							bind:this={avatarInput}
							type="file"
							accept="image/*"
							hidden
							onchange={(e) => {
								const file = e.currentTarget.files?.[0];
								if (file) run('avatar', async () => sdk.setAvatar({ data: await file.arrayBuffer(), mimetype: file.type }), 'Avatar updated');
							}}
						/>
						<div class="min-w-0">
							<p class="truncate text-base font-semibold">{me.displayName ?? me.userId}</p>
							<p class="truncate text-[13px] text-muted">{me.userId}</p>
						</div>
					</div>

					<p class="label mt-8 mb-2 px-1">Profile</p>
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
								<input id="display-name" class="field h-8 w-52" bind:value={name} onfocus={() => (editingName = true)} />
								{#if name.trim() && name !== me.displayName}
									<button class="btn-primary animate-fade" disabled={busy === 'name'}>Save</button>
								{/if}
							</span>
						</form>
						<div class="setting">
							<span>User ID</span>
							{@render copyable(me.userId ?? '', false)}
						</div>
					</div>

					<p class="label mt-8 mb-2 px-1">Session</p>
					<div class="settings-group">
						<div class="setting">
							<span>Homeserver</span>
							<span class="truncate text-muted">{me.homeserver?.replace(/^https?:\/\/|\/$/g, '')}</span>
						</div>
						<div class="setting">
							<span>Device</span>
							{@render copyable(me.deviceId ?? '', true)}
						</div>
						<div class="setting">
							<span>Account and devices</span>
							<button class="btn-soft" onclick={manageAccount}>Manage<span class="icon-[lucide--arrow-up-right] size-3.5 text-subtle"></span></button>
						</div>
					</div>
				{:else if ui.settings === 'emoji'}
					<h2 class="text-lg font-semibold tracking-tight">Emoji</h2>
					<p class="label mt-6 mb-2 px-1">Your emoji and stickers</p>
					<PackEditor content={emotes.user?.content ?? {}} editable onsave={(c) => emotes.saveUser(c)} />
					{#if emotes.global.length}
						<p class="label mt-8 mb-2 px-1">From rooms, in every room</p>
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
				{:else if ui.settings === 'notifications'}
					<NotificationSettings />
				{:else if ui.settings === 'sessions'}
					<Sessions />
				{:else if ui.settings === 'security'}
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

					<p class="label mt-8 mb-2 px-1">Recovery</p>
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

					<p class="label mt-8 mb-2 px-1">Privacy</p>
					<div class="settings-group">
						{@render toggle('Send read receipts', privacy.readReceipts !== false, (on) => setPrivacy({ readReceipts: on }))}
						{@render toggle('Show when you’re typing', privacy.typing !== false, (on) => setPrivacy({ typing: on }))}
						{@render toggle('Link previews', prefs.linkPreviews, (on) => prefs.set('linkPreviews', on))}
						{#if prefs.linkPreviews}
							{@render toggle('Link previews in encrypted rooms', prefs.linkPreviewsEncrypted, (on) => prefs.set('linkPreviewsEncrypted', on))}
						{/if}
						{#each ignored as userId (userId)}
							<div class="setting">
								<span class="min-w-0 truncate">Ignoring <span class="text-muted">{userId}</span></span>
								<button class="btn-soft" onclick={() => sdk.unignoreUser(userId).then(loadIgnored)}>Unignore</button>
							</div>
						{/each}
					</div>

					<p class="label mt-8 mb-2 px-1">Identity</p>
					<div class="settings-group">
						<div class="setting">
							<span>Reset identity</span>
							{#if !reset}
								<button
									class="btn-danger"
									disabled={!!busy}
									onclick={() =>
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

					<div class="settings-group mt-6">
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
					</div>

					{#snippet themeCard(t: { id: string; name: string; swatch: readonly string[] }, selected: boolean, pick: () => void)}
						{@const [rail, side, main, raised, fg, accent] = t.swatch}
						<button class="group text-left" onclick={pick}>
							<span class="block overflow-hidden rounded-xl border-2 transition-colors {selected ? 'border-accent' : 'border-line group-hover:border-line-strong'}">
								<span class="flex aspect-[16/10]" style="background:{main}">
									<span class="w-[12%]" style="background:{rail}"></span>
									<span class="flex w-[28%] flex-col gap-1.5 p-2" style="background:{side}">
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

					<p class="label mt-8 mb-2 px-1">Light theme</p>
					<div class="grid grid-cols-3 gap-3">
						{#each LIGHT_THEMES as t (t.id)}
							{@render themeCard(t, theme.light === t.id, () => theme.setLight(t.id))}
						{/each}
					</div>

					<p class="label mt-8 mb-2 px-1">Dark theme</p>
					<div class="grid grid-cols-3 gap-3">
						{#each DARK_THEMES as t (t.id)}
							{@render themeCard(t, theme.dark === t.id, () => theme.setDark(t.id))}
						{/each}
					</div>
				{/if}
			</div>
		</div>
	</div>
</Dialog>
