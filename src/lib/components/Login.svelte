<script lang="ts">
	import { fromAction } from 'svelte/attachments';
	import { onDestroy } from 'svelte';
	import { expiredLogin, type LoginDetails } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { session } from '#lib/client/state.svelte.ts';

	const autofocus = (el: HTMLInputElement) => el.focus();

	let server = $state(localStorage.getItem('login.server') ?? import.meta.env.VITE_HOMESERVER ?? 'matrix.org');
	let details = $state<LoginDetails | undefined>();
	let username = $state('');
	let password = $state('');
	let busy = $state(false);
	let error = $state<string | undefined>(session.value.error);
	let waitingForPopup = $state(false);
	let blockedUrl = $state<string | undefined>();
	/** The sign-in page open in its own window, to bring back if it's lost behind this one. */
	let popupUrl = $state<string>();
	let popup: Window | null = null;
	let stopWatching: (() => void) | undefined;
	onDestroy(() => stopWatching?.());

	function resetForm() {
		if (details?.supportsOAuth) void sdk.abortOAuth(details.flowId).catch(() => {});
		details = undefined;
		blockedUrl = popupUrl = undefined;
		password = '';
		username = '';
		error = undefined;
	}

	/** Gives up on a server that doesn't answer, rather than spinning for ever. */
	function within<T>(ms: number, p: Promise<T>, what: string): Promise<T> {
		let timer: ReturnType<typeof setTimeout>;
		const timeout = new Promise<T>((_, no) => { timer = setTimeout(() => no(new Error(what)), ms); });
		return Promise.race([p, timeout]).finally(() => clearTimeout(timer));
	}

	async function discover(e: SubmitEvent) {
		e.preventDefault();
		if (busy || waitingForPopup) return;
		resetForm();
		busy = true;
		try {
			const d = await within(20_000, sdk.discover(server), `${server.trim()} didn’t answer. Check the address, or try again.`);
			if (!d.slidingSync) {
				error = `${server} doesn’t support sliding sync`;
				return;
			}
			if (!d.supportsOAuth && !d.supportsPassword) {
				error = `${server} has no supported sign-in method`;
				return;
			}
			localStorage.setItem('login.server', server);
			details = d;
			if (d.supportsOAuth) await oauth(d.flowId);
		} catch (err) {
			error = (err as Error).message;
		} finally {
			busy = false;
		}
	}

	function oauthConfig() {
		const origin = location.origin;
		const local = /^https?:\/\/(localhost|127\.0\.0\.1|\[::1\])(:|$)/.test(origin);
		return {
			clientName: 'Chat',
			redirectUri: `${origin}/oauth/callback`,
			// Authorization servers need an https client URI; a loopback origin isn't one. The
			// loopback redirect is still accepted, as for native apps.
			clientUri: local ? 'https://aza.network' : origin,
			logoUri: undefined
		};
	}

	async function oauth(flowId: string) {
		busy = true;
		error = undefined;
		try {
			const { url } = await sdk.startOAuth({ flowId, ...oauthConfig() });
			popupUrl = url;
			const w = window.open(url, 'oauth', 'popup,width=520,height=720');
			if (!w) {
				blockedUrl = url;
				return;
			}
			watch(w, flowId, url);
		} catch (err) {
			error = (err as Error).message;
		} finally {
			busy = false;
		}
	}

	function openBlocked() {
		if (!blockedUrl || !details || busy) return;
		const url = blockedUrl;
		const w = window.open(blockedUrl, 'oauth', 'popup,width=520,height=720');
		if (!w) return;
		blockedUrl = undefined;
		watch(w, details.flowId, url);
	}

	/** Bring the sign-in window back to the front, or open it again if it's gone. */
	function reopen() {
		if (popup && !popup.closed) return popup.focus();
		if (popupUrl) popup = window.open(popupUrl, 'oauth', 'popup,width=520,height=720');
	}

	function cancelOAuth() {
		stopWatching?.();
		popup?.close();
		resetForm();
	}

	// The sign-in page reports back on a BroadcastChannel from /oauth/callback. Waiting doesn't
	// end when the window seems closed: a page that cuts itself off from its opener (as some sign-in
	// providers' do) reads as closed while you're still signing in there.
	function watch(w: Window, flowId: string, url: string) {
		const state = new URL(url).searchParams.get('state');
		popup = w;
		waitingForPopup = true;
		const channel = new BroadcastChannel('chat-oauth');
		stopWatching = () => {
			channel.close();
			waitingForPopup = false;
			stopWatching = undefined;
		};
		channel.onmessage = async (ev: MessageEvent<{ url: string }>) => {
			// Every open tab receives every popup's callback.
			const callback = URL.parse(ev.data?.url);
			if (!state || callback?.searchParams.get('state') !== state) return;
			stopWatching?.();
			busy = true;
			try {
				await sdk.finishOAuth({ flowId, callbackUrl: callback.href });
			} catch (err) {
				error = (err as Error).message;
			} finally {
				busy = false;
			}
		};
	}

	async function passwordLogin(e: SubmitEvent) {
		e.preventDefault();
		if (busy || !details) return;
		busy = true;
		error = undefined;
		try {
			await sdk.loginPassword({ flowId: details.flowId, username, password, deviceName: deviceName() });
		} catch (err) {
			if ((err as Error).message === expiredLogin) resetForm();
			error = (err as Error).message;
		} finally {
			busy = false;
		}
	}

	function deviceName() {
		const ua = navigator.userAgent;
		const browser = /Firefox\//.test(ua) ? 'Firefox' : /Edg\//.test(ua) ? 'Edge' : /Chrome\//.test(ua) ? 'Chrome' : /Safari\//.test(ua) ? 'Safari' : 'Browser';
		const os = /Mac OS X/.test(ua) ? 'macOS' : /Windows/.test(ua) ? 'Windows' : /Android/.test(ua) ? 'Android' : /iPhone|iPad/.test(ua) ? 'iOS' : /Linux/.test(ua) ? 'Linux' : '';
		return `Chat on ${browser}${os ? ` (${os})` : ''}`;
	}
</script>

<main class="login relative grid h-full place-items-center overflow-hidden bg-main p-6">
	<div class="w-full max-w-[360px] pb-[6vh]">
		{#if session.value.status === 'restoring' || session.value.status === 'booting'}
			<div class="grid place-items-center text-subtle">
				<span class="icon-[lucide--loader-circle] size-5 animate-spin"></span>
			</div>
		{:else}
			<img class="rise mark size-14" style="--i: 0" src="/favicon.svg" alt="" draggable="false" />
			<h1 class="rise mt-8 text-[36px] leading-[1.05] font-bold tracking-[-0.035em]" style="--i: 1">{details && !details.supportsOAuth ? 'Sign in' : 'Sign in to Chat'}</h1>
			{#if details && !details.supportsOAuth}
				<button class="rise -my-1.5 mt-0 flex min-h-11 items-center gap-1.5 rounded-full text-[15px] text-muted transition-colors hover:text-fg" style="--i: 2" disabled={busy} onclick={resetForm}>
					{details.homeserver.replace(/^https?:\/\/|\/$/g, '')}
					<span class="icon-[lucide--pencil] size-3.5"></span>
				</button>
			{/if}

			{#if !details || details.supportsOAuth}
				<form onsubmit={discover} class="rise mt-8 space-y-3" style="--i: 3">
					<label class="block">
						<span class="mb-2 block px-1 text-[13px] font-medium text-muted">Homeserver</span>
						<span class="pill-field">
							<span class="icon-[lucide--server] size-4 shrink-0"></span>
							<input bind:value={server} oninput={resetForm} autocomplete="url" spellcheck="false" autocapitalize="off" required disabled={busy || waitingForPopup} />
						</span>
					</label>
					{#if waitingForPopup}
						<div class="rounded-[20px] bg-sunken p-4 text-[14px] text-muted" role="status">
							<p class="flex items-center gap-2.5 text-fg">
								<span class="icon-[lucide--loader-circle] size-4 shrink-0 animate-spin text-subtle"></span>Finish signing in in the window that opened.
							</p>
							<div class="mt-3.5 flex gap-2">
								<button type="button" class="btn-soft h-9 flex-1 rounded-full" onclick={reopen}>Show it again</button>
								<button type="button" class="btn-ghost h-9 flex-1 rounded-full" onclick={cancelOAuth}>Cancel</button>
							</div>
						</div>
					{:else}
						<button class="go btn-primary w-full" disabled={busy || !server.trim()}>
							{#if busy}<span class="icon-[lucide--loader-circle] size-4 animate-spin"></span>Connecting{:else}Continue<span class="arrow icon-[lucide--arrow-right] size-4"></span>{/if}
						</button>
					{/if}
					{#if blockedUrl}
						<button type="button" class="btn-soft h-12 w-full rounded-full" onclick={openBlocked}>
							Open sign-in window<span class="icon-[lucide--arrow-up-right] size-4 text-subtle"></span>
						</button>
					{/if}
				</form>
			{:else}
				<form onsubmit={passwordLogin} class="rise mt-8 space-y-3" style="--i: 3">
					<label class="pill-field">
						<span class="icon-[lucide--at-sign] size-4 shrink-0"></span>
						<input placeholder="Username" aria-label="Username" bind:value={username} autocomplete="username" autocapitalize="off" spellcheck="false" required {@attach fromAction(autofocus)} />
					</label>
					<label class="pill-field">
						<span class="icon-[lucide--lock] size-4 shrink-0"></span>
						<input type="password" placeholder="Password" aria-label="Password" bind:value={password} autocomplete="current-password" required />
					</label>
					<button class="go btn-primary w-full" disabled={busy}>
						{#if busy}<span class="icon-[lucide--loader-circle] size-4 animate-spin"></span>Signing in{:else}Sign in<span class="arrow icon-[lucide--arrow-right] size-4"></span>{/if}
					</button>
				</form>
			{/if}

			{#if error}
				<!-- In line with the fields above: their gap, their inset, their round ends. -->
				<p class="shake mt-3 flex items-start gap-2.5 rounded-[24px] bg-danger/10 px-[18px] py-2.5 text-[13.5px] text-danger" role="alert">
					<span class="icon-[lucide--circle-alert] mt-0.5 size-4 shrink-0"></span>{error}
				</p>
			{/if}
		{/if}
	</div>
</main>

<style>
	/* A faint wash of the accent from the top, so the page isn't a blank sheet. */
	.login::before {
		content: '';
		position: absolute;
		inset: -40% -20% auto;
		height: 90%;
		background: radial-gradient(closest-side, color-mix(in oklch, var(--color-accent) 14%, transparent), transparent);
		pointer-events: none;
	}
	.login > div {
		position: relative;
	}
	.mark {
		filter: drop-shadow(0 6px 16px color-mix(in oklch, #7c3aed 35%, transparent));
	}
	/* The same round field as the sidebar's search, a size up. */
	.pill-field {
		display: flex;
		height: 48px;
		align-items: center;
		gap: 10px;
		border-radius: 999px;
		background: var(--color-sunken);
		padding: 0 18px;
		color: var(--color-subtle);
		transition: box-shadow 150ms, color 150ms;
	}
	.pill-field:focus-within {
		color: var(--color-fg);
		box-shadow: 0 0 0 2px var(--color-accent);
	}
	/* The whole pill is the field (each is a label): the input fills its height too. */
	.pill-field input {
		min-width: 0;
		flex: 1;
		align-self: stretch;
		background: transparent;
		font-size: 16px;
		color: var(--color-fg);
		outline: none;
	}
	.pill-field input::placeholder {
		color: var(--color-subtle);
	}
	.pill-field input:disabled {
		color: var(--color-muted);
	}
	.go {
		height: 48px;
		border-radius: 999px;
		font-size: 15px;
		gap: 8px;
	}
	.go .arrow {
		transition: transform 200ms cubic-bezier(0.2, 0.8, 0.2, 1);
	}
	@media (hover: hover) {
		.go:hover:enabled .arrow {
			transform: translateX(3px);
		}
	}
	.rise {
		animation: rise 560ms cubic-bezier(0.2, 0.8, 0.2, 1) both;
		animation-delay: calc(var(--i) * 55ms);
	}
	@keyframes rise {
		from {
			opacity: 0;
			transform: translateY(10px);
		}
	}
	.shake {
		animation: shake 360ms cubic-bezier(0.36, 0.07, 0.19, 0.97);
	}
	@keyframes shake {
		20%,
		60% {
			transform: translateX(-4px);
		}
		40%,
		80% {
			transform: translateX(4px);
		}
	}
	@media (prefers-reduced-motion: reduce) {
		.rise,
		.shake {
			animation: none;
		}
	}
</style>
