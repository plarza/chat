<script lang="ts">
	import { fromAction } from 'svelte/attachments';
	import { sdk } from '#lib/client/bridge.ts';
	import { api } from '#lib/client/api.ts';
	import { crypto, session } from '#lib/client/state.svelte.ts';
	import { short } from '#lib/client/format.ts';
	import { toast } from './Toast.svelte';
	import { signOutSessions } from '#lib/client/actions.ts';
	import { tip } from '#lib/client/tooltip.ts';

	interface Device {
		device_id: string;
		display_name?: string;
		last_seen_ip?: string;
		last_seen_ts?: number;
	}

	let devices = $state.raw<Device[]>();
	let renaming = $state<string>();
	let newName = $state('');
	/** Devices waiting on a password to be signed out. */
	let pending = $state<string[]>();
	let password = $state('');
	let busy = $state(false);

	const me = $derived(session.value.deviceId);
	const current = $derived(devices?.find((d) => d.device_id === me));
	const others = $derived((devices ?? []).filter((d) => d.device_id !== me).sort((a, b) => (b.last_seen_ts ?? 0) - (a.last_seen_ts ?? 0)));

	const load = () => api.get<{ devices: Device[] }>('/_matrix/client/v3/devices').then((r) => (devices = r.devices), (e) => toast(e.message, 'danger'));
	$effect(() => void load());

	async function rename(d: Device) {
		const name = newName.trim();
		renaming = undefined;
		if (!name || name === d.display_name) return;
		try {
			await api.put(`/_matrix/client/v3/devices/${encodeURIComponent(d.device_id)}`, { display_name: name });
			await load();
		} catch (e) {
			toast((e as Error).message, 'danger');
		}
	}

	async function signOut(ids: string[], pw?: string) {
		if (!pw && !(await signOutSessions(ids.length))) return;
		busy = true;
		try {
			const r = await sdk.deleteDevices({ deviceIds: $state.snapshot(ids), password: pw });
			if (r === 'password') pending = ids;
			else if (r === 'unsupported') {
				const url = await sdk.accountUrl().catch(() => undefined);
				if (url) window.open(url, '_blank', 'noopener');
				else toast('Your server doesn’t allow this here', 'danger');
			} else {
				pending = undefined;
				password = '';
				toast(ids.length === 1 ? 'Signed out' : `Signed out ${ids.length} sessions`);
				await load();
			}
		} catch (e) {
			toast((e as Error).message, 'danger');
		} finally {
			busy = false;
		}
	}

	/** A phone or a computer, going by the name its app gave it. */
	const icon = (d: Device) => (/iphone|ipad|android|mobile|ios\b|phone/i.test(d.display_name ?? '') ? 'icon-[lucide--smartphone]' : 'icon-[lucide--monitor]');
	const seen = (d: Device) => [d.last_seen_ts ? `Active ${short(d.last_seen_ts)}` : undefined, d.last_seen_ip].filter(Boolean).join(' · ');
</script>

{#snippet row(d: Device, isMe: boolean)}
	<div class="setting">
		<span class="flex min-w-0 flex-1 items-center gap-3">
			<span class="grid size-9 shrink-0 place-items-center rounded-full bg-raised text-muted"><span class="{icon(d)} size-[18px]"></span></span>
			<span class="min-w-0 flex-1">
				{#if renaming === d.device_id}
					<!-- svelte-ignore a11y_autofocus -->
					<input class="field h-8 w-full rounded-full text-sm" aria-label="Session name" bind:value={newName} autofocus onkeydown={(e) => (e.key === 'Enter' ? rename(d) : e.key === 'Escape' && (renaming = undefined))} onblur={() => rename(d)} />
				{:else}
					<!-- A session without a name is named as one: its ID is an identifier, not a title. -->
					<span class="block truncate">{d.display_name || 'Unnamed session'}</span>
				{/if}
				<span class="block truncate text-sm text-muted">
					{#if isMe}
						<span class={crypto.value.verification === 'verified' ? 'text-success' : 'text-warning'}>{crypto.value.verification === 'verified' ? 'Verified' : 'Not verified'}</span> · {d.device_id}
					{:else}
						{[seen(d), d.display_name ? '' : d.device_id].filter(Boolean).join(' · ') || d.device_id}
					{/if}
				</span>
			</span>
		</span>
		<span class="flex shrink-0 gap-1">
			<button class="icon-btn size-8 rounded-full" aria-label="Rename" {@attach fromAction(tip, () => ({ text: 'Rename' }))} onclick={() => ((renaming = d.device_id), (newName = d.display_name ?? ''))}><span class="icon-[lucide--pencil] size-4"></span></button>
			{#if !isMe}<button class="icon-btn size-8 rounded-full hover:bg-danger/10 hover:text-danger" aria-label="Sign out" {@attach fromAction(tip, () => ({ text: 'Sign out' }))} disabled={busy} onclick={() => signOut([d.device_id])}><span class="icon-[lucide--log-out] size-4"></span></button>{/if}
		</span>
	</div>
{/snippet}

{#if !devices}
	<div class="flex justify-center py-20 text-subtle"><span class="icon-[lucide--loader-circle] size-5 animate-spin"></span></div>
{:else}
	{#if pending}
		<form class="animate-fade mt-6 rounded-[22px] bg-sunken p-4" onsubmit={(e) => (e.preventDefault(), signOut(pending!, password))}>
			<p class="text-sm">Enter your password to sign out {pending.length === 1 ? 'this session' : `${pending.length} sessions`}.</p>
			<div class="mt-3 flex gap-2">
				<!-- svelte-ignore a11y_autofocus -->
				<input class="field h-9 rounded-full border-0 bg-main" type="password" bind:value={password} placeholder="Password" autocomplete="current-password" autofocus />
				<button type="button" class="btn-ghost" onclick={() => ((pending = undefined), (password = ''))}>Cancel</button>
				<button class="btn-danger-solid" disabled={busy || !password}>Sign out</button>
			</div>
		</form>
	{/if}

	<p class="label mt-6 mb-2 px-1">This session</p>
	<div class="settings-group">
		{#if current}{@render row(current, true)}{/if}
	</div>

	{#if others.length}
		<div class="sessions-head mt-8 mb-2 flex items-center justify-between px-1">
			<p class="label">Other sessions</p>
			<button class="text-sm font-medium text-danger hover:underline disabled:opacity-50" disabled={busy} onclick={() => signOut(others.map((d) => d.device_id))}>Sign out all</button>
		</div>
		<div class="settings-group">
			{#each others as d (d.device_id)}{@render row(d, false)}{/each}
		</div>
	{/if}
{/if}
