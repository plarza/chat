<script lang="ts">
	import type { LoginDetails } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { session } from '#lib/client/state.svelte.ts';
	import { native } from '#lib/client/native.ts';
	import mark from '../../../static/favicon.svg?raw';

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

	/** Gives up on a server that doesn't answer, rather than spinning for ever. */
	function within<T>(ms: number, p: Promise<T>, what: string): Promise<T> {
		return Promise.race([p, new Promise<T>((_, no) => setTimeout(() => no(new Error(what)), ms))]);
	}

	async function discover(e: SubmitEvent) {
		e.preventDefault();
		busy = true;
		error = undefined;
		details = undefined;
		try {
			const d = await within(20_000, sdk.discover(server), `${server.trim()} didn’t answer. Check the address, or try again.`);
			if (!d.slidingSync) {
				error = `${server} doesn't support sliding sync`;
				return;
			}
			if (!d.supportsOAuth && !d.supportsPassword) {
				error = `${server} has no supported sign-in method`;
				return;
			}
			localStorage.setItem('login.server', server);
			details = d;
			if (d.supportsOAuth) await oauth();
		} catch (err) {
			error = (err as Error).message;
		} finally {
			busy = false;
		}
	}

	function oauthConfig() {
		// The iOS app signs in like a native app: a private-use scheme, the reverse of its domain,
		// which the system's sign-in sheet hands straight back.
		if (native) return { clientName: 'Chat', redirectUri: 'network.aza.chat:/oauth/callback', clientUri: 'https://chat.aza.network', logoUri: undefined };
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

	async function oauth() {
		busy = true;
		error = undefined;
		try {
			const { url } = await sdk.startOAuth(oauthConfig());
			if (native) {
				const callback = (await native.post({ kind: 'authenticate', url })) as string | null;
				if (!callback) {
					await sdk.abortOAuth();
					return;
				}
				await sdk.finishOAuth(callback);
				return;
			}
			popupUrl = url;
			const w = window.open(url, 'oauth', 'popup,width=520,height=720');
			if (!w) {
				blockedUrl = url;
				return;
			}
			watch(w);
		} catch (err) {
			error = (err as Error).message;
		} finally {
			busy = false;
		}
	}

	function openBlocked() {
		if (!blockedUrl) return;
		const w = window.open(blockedUrl, 'oauth', 'popup,width=520,height=720');
		blockedUrl = undefined;
		if (w) watch(w);
	}

	/** Bring the sign-in window back to the front, or open it again if it's gone. */
	function reopen() {
		if (popup && !popup.closed) return popup.focus();
		if (popupUrl) popup = window.open(popupUrl, 'oauth', 'popup,width=520,height=720');
	}

	function cancelOAuth() {
		stopWatching?.();
		popup?.close();
		void sdk.abortOAuth();
	}

	// The sign-in page reports back on a BroadcastChannel from /oauth/callback. Waiting doesn't
	// end when the window seems closed: a page that cuts itself off from its opener (as some sign-in
	// providers' do) reads as closed while you're still signing in there.
	function watch(w: Window) {
		popup = w;
		waitingForPopup = true;
		const channel = new BroadcastChannel('chat-oauth');
		stopWatching = () => {
			channel.close();
			waitingForPopup = false;
			stopWatching = undefined;
		};
		channel.onmessage = async (ev: MessageEvent<{ url: string }>) => {
			stopWatching?.();
			busy = true;
			try {
				await sdk.finishOAuth(ev.data.url);
			} catch (err) {
				error = (err as Error).message;
			} finally {
				busy = false;
			}
		};
	}

	async function passwordLogin(e: SubmitEvent) {
		e.preventDefault();
		busy = true;
		error = undefined;
		try {
			await sdk.loginPassword({ username, password, deviceName: deviceName() });
		} catch (err) {
			error = (err as Error).message;
		} finally {
			busy = false;
		}
	}

	function deviceName() {
		if (native) return 'Chat on iPhone';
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
			<div class="rise mark size-14" style="--i: 0" aria-hidden="true">{@html mark}</div>
			<h1 class="rise mt-7 text-[27px] leading-tight font-semibold tracking-[-0.025em]" style="--i: 1">{details && !details.supportsOAuth ? 'Sign in' : 'Sign in to Chat'}</h1>
			{#if details && !details.supportsOAuth}
				<button class="rise mt-1.5 flex items-center gap-1.5 rounded-full text-[15px] text-muted transition-colors hover:text-fg" style="--i: 2" onclick={() => ((details = undefined), (error = undefined))}>
					{details.homeserver.replace(/^https?:\/\/|\/$/g, '')}
					<span class="icon-[lucide--pencil] size-3.5"></span>
				</button>
			{:else}
				<p class="rise mt-1.5 text-[15px] text-muted" style="--i: 2">With your Matrix account, from any homeserver.</p>
			{/if}

			{#if !details || details.supportsOAuth}
				<form onsubmit={discover} class="rise mt-8 space-y-3" style="--i: 3">
					<label class="block">
						<span class="mb-2 block px-1 text-[13px] font-medium text-muted">Homeserver</span>
						<span class="pill-field">
							<span class="icon-[lucide--server] size-4 shrink-0"></span>
							<input bind:value={server} autocomplete="url" spellcheck="false" autocapitalize="off" required disabled={busy || waitingForPopup} />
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
					<span class="pill-field">
						<span class="icon-[lucide--at-sign] size-4 shrink-0"></span>
						<input placeholder="Username" aria-label="Username" bind:value={username} autocomplete="username" autocapitalize="off" spellcheck="false" required use:autofocus />
					</span>
					<span class="pill-field">
						<span class="icon-[lucide--lock] size-4 shrink-0"></span>
						<input type="password" placeholder="Password" aria-label="Password" bind:value={password} autocomplete="current-password" required />
					</span>
					<button class="go btn-primary w-full" disabled={busy || !username.trim() || !password}>
						{#if busy}<span class="icon-[lucide--loader-circle] size-4 animate-spin"></span>Signing in{:else}Sign in<span class="arrow icon-[lucide--arrow-right] size-4"></span>{/if}
					</button>
				</form>
			{/if}

			{#if error}
				<p class="shake mt-4 flex items-start gap-2 rounded-2xl bg-danger/10 px-3.5 py-2.5 text-[13.5px] text-danger" role="alert">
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
	.mark :global(svg) {
		display: block;
		width: 100%;
		height: 100%;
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
	.pill-field input {
		min-width: 0;
		flex: 1;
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
	.go:hover:enabled .arrow {
		transform: translateX(3px);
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
