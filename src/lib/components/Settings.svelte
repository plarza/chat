<script lang="ts">
	import type { IdentityReset } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { crypto, session, ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import Dialog from './Dialog.svelte';
	import { verifyDevice } from './Verification.svelte';

	const tabs = [
		{ id: 'account', label: 'Account', icon: 'icon-[lucide--user]' },
		{ id: 'security', label: 'Security', icon: 'icon-[lucide--shield]' },
		{ id: 'appearance', label: 'Appearance', icon: 'icon-[lucide--palette]' }
	] as const;

	const me = $derived(session.value);
	const c = $derived(crypto.value);

	let name = $state(session.value.displayName ?? '');
	let busy = $state<string>();
	let error = $state<string>();
	let notice = $state<string>();
	let recoveryKey = $state('');
	let shownKey = $state<string>();
	let reset = $state<IdentityReset>();
	let resetPassword = $state('');
	let theme = $state(localStorage.getItem('theme') ?? 'system');
	let avatarInput = $state<HTMLInputElement>();

	async function run(label: string, fn: () => Promise<unknown>) {
		busy = label;
		error = notice = undefined;
		try {
			await fn();
		} catch (e) {
			error = (e as Error).message;
		} finally {
			busy = undefined;
		}
	}

	function setTheme(t: string) {
		theme = t;
		localStorage.setItem('theme', t);
		if (t === 'system') delete document.documentElement.dataset.theme;
		else document.documentElement.dataset.theme = t;
	}

	async function manageAccount() {
		const url = await sdk.accountUrl();
		if (url) window.open(url, '_blank', 'noopener');
	}

	async function uploadAvatar(file: File) {
		await run('avatar', async () => sdk.setAvatar({ data: await file.arrayBuffer(), mimetype: file.type }));
	}
</script>

<Dialog onclose={() => (ui.settings = false)} width={760}>
	<div class="-mx-5 -mt-5 -mb-5 flex min-h-[520px] max-sm:flex-col">
		<nav class="flex shrink-0 gap-1 bg-sidebar p-3 sm:w-48 sm:flex-col">
			<p class="label px-2 pt-1 pb-2 max-sm:hidden">Settings</p>
			{#each tabs as t (t.id)}
				<button class="row h-9" aria-current={ui.settings === t.id ? 'page' : undefined} onclick={() => (ui.settings = t.id)}>
					<span class="{t.icon} size-4"></span>{t.label}
				</button>
			{/each}
			<span class="flex-1"></span>
			<button class="row h-9 text-danger hover:text-danger" onclick={() => sdk.logout()}>
				<span class="icon-[lucide--log-out] size-4"></span>Sign out
			</button>
		</nav>

		<div class="relative min-w-0 flex-1 p-6">
			<button class="icon-btn absolute top-3 right-3" aria-label="Close" onclick={() => (ui.settings = false)}><span class="icon-[lucide--x] size-5"></span></button>

			{#if ui.settings === 'account'}
				<h2 class="mb-5 text-lg font-semibold">Account</h2>
				<div class="flex items-center gap-4">
					<button class="group relative rounded-full" title="Change avatar" onclick={() => avatarInput?.click()}>
						<Avatar mxc={me.avatarUrl} name={me.displayName ?? me.userId ?? '?'} id={me.userId} size={72} />
						<span class="absolute inset-0 grid place-items-center rounded-full bg-black/50 text-white opacity-0 group-hover:opacity-100">
							<span class="icon-[lucide--camera] size-6"></span>
						</span>
					</button>
					<input bind:this={avatarInput} type="file" accept="image/*" hidden onchange={(e) => e.currentTarget.files?.[0] && uploadAvatar(e.currentTarget.files[0])} />
					<div class="min-w-0">
						<p class="truncate text-lg font-semibold">{me.displayName ?? me.userId}</p>
						<p class="truncate text-sm text-muted">{me.userId}</p>
					</div>
				</div>
				<form class="mt-6 max-w-sm space-y-2" onsubmit={(e) => (e.preventDefault(), run('name', () => sdk.setDisplayName(name.trim())))}>
					<label class="block text-sm text-muted" for="display-name">Display name</label>
					<div class="flex gap-2">
						<input id="display-name" class="field" bind:value={name} />
						<button class="btn-soft" disabled={busy === 'name' || !name.trim() || name === me.displayName}>Save</button>
					</div>
				</form>
				<div class="mt-6 space-y-1 text-sm text-muted">
					<p>Homeserver: <span class="text-fg">{me.homeserver}</span></p>
					<p>Device: <span class="font-mono text-fg">{me.deviceId}</span></p>
				</div>
				<button class="btn-soft mt-5" onclick={manageAccount}><span class="icon-[lucide--external-link] size-4"></span> Manage account and devices</button>
			{:else if ui.settings === 'security'}
				<h2 class="mb-5 text-lg font-semibold">Security & encryption</h2>

				<section class="rounded-lg border border-line p-4">
					<div class="flex items-start gap-3">
						<span class="{c.verification === 'verified' ? 'icon-[lucide--shield-check] text-success' : 'icon-[lucide--shield-alert] text-warning'} mt-0.5 size-6 shrink-0"></span>
						<div class="flex-1">
							<p class="font-semibold">{c.verification === 'verified' ? 'This device is verified' : 'This device isn’t verified'}</p>
							<p class="text-sm text-muted">
								{c.verification === 'verified'
									? 'Your other devices and contacts trust messages from this one.'
									: 'Verify it with another device, or enter your recovery key, to read your encrypted history.'}
							</p>
							{#if c.verification !== 'verified'}
								<button class="btn-primary mt-3" disabled={!!busy || c.hasOtherDevices === false} onclick={() => run('verify', verifyDevice)}>
									<span class="icon-[lucide--smartphone] size-4"></span> Verify with another device
								</button>
							{/if}
						</div>
					</div>
				</section>

				<section class="mt-4 rounded-lg border border-line p-4">
					<p class="font-semibold">Recovery</p>
					<p class="text-sm text-muted">
						{#if c.recovery === 'enabled'}Your keys are backed up. A recovery key restores them on a new device.
						{:else if c.recovery === 'incomplete'}Recovery is set up, but this device doesn’t have your keys yet. Enter your recovery key.
						{:else if c.recovery === 'disabled'}Set up recovery so you never lose your message history.
						{:else}Checking…{/if}
					</p>
					{#if c.enabling}
						<p class="mt-2 text-sm text-accent">{c.enabling.step}{c.enabling.total ? ` (${c.enabling.done}/${c.enabling.total})` : ''}…</p>
					{/if}

					{#if c.recovery === 'incomplete' || c.verification === 'unverified'}
						<form class="mt-3 flex gap-2" onsubmit={(e) => (e.preventDefault(), run('recover', async () => { await sdk.recover(recoveryKey); recoveryKey = ''; notice = 'Keys restored.'; }))}>
							<input class="field font-mono text-sm" placeholder="Recovery key or passphrase" bind:value={recoveryKey} autocomplete="off" spellcheck="false" />
							<button class="btn-primary" disabled={busy === 'recover' || !recoveryKey.trim()}>
								{#if busy === 'recover'}<span class="icon-[lucide--loader-circle] size-4 animate-spin"></span>{/if}Restore
							</button>
						</form>
					{/if}

					<div class="mt-3 flex flex-wrap gap-2">
						{#if c.recovery === 'disabled'}
							<button class="btn-primary" disabled={!!busy} onclick={() => run('enable', async () => (shownKey = await sdk.enableRecovery()))}>Set up recovery</button>
						{:else if c.recovery === 'enabled'}
							<button class="btn-soft" disabled={!!busy} onclick={() => run('rotate', async () => (shownKey = await sdk.resetRecoveryKey()))}>Change recovery key</button>
						{/if}
					</div>

					{#if shownKey}
						<div class="mt-4 rounded-md bg-rail p-3">
							<p class="mb-2 text-sm text-muted">Your new recovery key. Store it somewhere safe: it’s the only way to restore your history if you lose all your devices.</p>
							<p class="font-mono text-sm break-all select-all">{shownKey}</p>
							<button class="btn-soft mt-3" onclick={() => navigator.clipboard.writeText(shownKey!)}><span class="icon-[lucide--copy] size-4"></span> Copy</button>
						</div>
					{/if}
					<p class="mt-3 text-xs text-subtle">Key storage: {c.backup}</p>
				</section>

				<section class="mt-4 rounded-lg border border-danger/30 p-4">
					<p class="font-semibold">Reset your identity</p>
					<p class="text-sm text-muted">If you've lost your recovery key and every other device. You'll lose access to your encrypted history, and contacts will need to verify you again.</p>
					{#if !reset}
						<button class="btn-danger mt-3" disabled={!!busy} onclick={() => run('reset', async () => { reset = await sdk.resetIdentity(); if (!reset) notice = 'Identity reset.'; })}>Reset identity</button>
					{:else if reset.kind === 'oauth'}
						<p class="mt-3 text-sm">Approve the reset with your account provider, then confirm here.</p>
						<div class="mt-2 flex gap-2">
							<a class="btn-soft" href={reset.approvalUrl} target="_blank" rel="noopener">Approve</a>
							<button class="btn-danger" disabled={!!busy} onclick={() => run('reset', async () => { await sdk.confirmIdentityReset({}); reset = undefined; notice = 'Identity reset.'; })}>
								{#if busy === 'reset'}<span class="icon-[lucide--loader-circle] size-4 animate-spin"></span>{/if}Confirm reset
							</button>
							<button class="btn-ghost" onclick={() => (sdk.cancelIdentityReset(), (reset = undefined))}>Cancel</button>
						</div>
					{:else}
						<form class="mt-3 flex gap-2" onsubmit={(e) => (e.preventDefault(), run('reset', async () => { await sdk.confirmIdentityReset({ password: resetPassword }); reset = undefined; notice = 'Identity reset.'; }))}>
							<input class="field" type="password" placeholder="Your password" bind:value={resetPassword} />
							<button class="btn-danger" disabled={!!busy}>Confirm</button>
						</form>
					{/if}
				</section>
			{:else}
				<h2 class="mb-5 text-lg font-semibold">Appearance</h2>
				<p class="label mb-2">Theme</p>
				<div class="grid max-w-md grid-cols-3 gap-3">
					{#each [['system', 'System', 'icon-[lucide--monitor]'], ['dark', 'Dark', 'icon-[lucide--moon]'], ['light', 'Light', 'icon-[lucide--sun]']] as [id, label, icon] (id)}
						<button class="flex flex-col items-center gap-2 rounded-lg border-2 p-4 transition-colors {theme === id ? 'border-accent bg-accent-soft' : 'border-line hover:border-line-strong'}" onclick={() => setTheme(id)}>
							<span class="{icon} size-6"></span><span class="text-sm">{label}</span>
						</button>
					{/each}
				</div>

			{/if}

			{#if error}<p class="mt-4 rounded-md bg-danger/10 px-3 py-2 text-sm text-danger">{error}</p>{/if}
			{#if notice}<p class="mt-4 rounded-md bg-success/10 px-3 py-2 text-sm text-success">{notice}</p>{/if}
		</div>
	</div>
</Dialog>
