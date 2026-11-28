<script lang="ts">
	import type { LoginDetails } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { session } from '#lib/client/state.svelte.ts';

	let server = $state(localStorage.getItem('login.server') ?? 'matrix.org');
	let details = $state<LoginDetails | undefined>();
	let username = $state('');
	let password = $state('');
	let busy = $state(false);
	let error = $state<string | undefined>(session.value.error);
	let waitingForPopup = $state(false);
	let blockedUrl = $state<string | undefined>();

	async function discover(e: SubmitEvent) {
		e.preventDefault();
		busy = true;
		error = undefined;
		details = undefined;
		try {
			const d = await sdk.discover(server);
			if (!d.slidingSync) {
				error = `${server} doesn't support simplified sliding sync (MSC4186), which this app needs. Synapse and Tuwunel both do.`;
				return;
			}
			if (!d.supportsOAuth && !d.supportsPassword) {
				error = `${server} doesn't offer a sign-in method this app supports.`;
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
		const origin = location.origin;
		const local = /^https?:\/\/(localhost|127\.0\.0\.1|\[::1\])(:|$)/.test(origin);
		return {
			clientName: 'Chat',
			redirectUri: `${origin}/oauth/callback`,
			// Authorization servers need an https client URI; a loopback origin isn't one. The
			// loopback redirect is still accepted, as for native apps.
			clientUri: local ? 'https://aza.network' : origin,
			logoUri: local ? undefined : `${origin}/favicon.svg`
		};
	}

	async function oauth() {
		busy = true;
		error = undefined;
		try {
			const { url } = await sdk.startOAuth(oauthConfig());
			const popup = window.open(url, 'oauth', 'popup,width=520,height=720');
			if (!popup) {
				blockedUrl = url;
				return;
			}
			watch(popup);
		} catch (err) {
			error = (err as Error).message;
		} finally {
			busy = false;
		}
	}

	function openBlocked() {
		if (!blockedUrl) return;
		const popup = window.open(blockedUrl, 'oauth', 'popup,width=520,height=720');
		blockedUrl = undefined;
		if (popup) watch(popup);
	}

	function watch(popup: Window) {
		waitingForPopup = true;
		const channel = new BroadcastChannel('chat-oauth');
		const done = () => {
			clearInterval(timer);
			channel.close();
			waitingForPopup = false;
		};
		channel.onmessage = async (ev: MessageEvent<{ url: string }>) => {
			done();
			busy = true;
			try {
				await sdk.finishOAuth(ev.data.url);
			} catch (err) {
				error = (err as Error).message;
			} finally {
				busy = false;
			}
		};
		// The user closed the popup without finishing.
		const timer = setInterval(() => {
			if (popup.closed) {
				setTimeout(() => {
					if (waitingForPopup) {
						done();
						void sdk.abortOAuth();
					}
				}, 500);
			}
		}, 500);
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
		const ua = navigator.userAgent;
		const browser = /Firefox\//.test(ua) ? 'Firefox' : /Edg\//.test(ua) ? 'Edge' : /Chrome\//.test(ua) ? 'Chrome' : /Safari\//.test(ua) ? 'Safari' : 'Browser';
		const os = /Mac OS X/.test(ua) ? 'macOS' : /Windows/.test(ua) ? 'Windows' : /Android/.test(ua) ? 'Android' : /iPhone|iPad/.test(ua) ? 'iOS' : /Linux/.test(ua) ? 'Linux' : '';
		return `Chat on ${browser}${os ? ` (${os})` : ''}`;
	}
</script>

<main class="grid h-full place-items-center bg-rail p-4">
	<div class="pointer-events-none absolute inset-0 overflow-hidden" aria-hidden="true">
		<div class="absolute -top-40 left-1/2 h-[480px] w-[720px] -translate-x-1/2 rounded-full bg-accent/20 blur-[120px]"></div>
	</div>

	<div class="floating animate-pop relative w-full max-w-[400px] p-7">
		<div class="mb-6 flex items-center gap-3">
			<img src="/favicon.svg" alt="" class="size-9" />
			<div>
				<h1 class="text-lg font-semibold">Sign in</h1>
				<p class="text-sm text-muted">to your Matrix account</p>
			</div>
		</div>

		{#if session.value.status === 'restoring' || session.value.status === 'booting'}
			<div class="flex items-center gap-3 py-6 text-muted">
				<span class="icon-[lucide--loader-circle] size-5 animate-spin"></span>
				{session.value.status === 'booting' ? 'Starting…' : 'Restoring your session…'}
			</div>
		{:else if !details || details.supportsOAuth}
			<form onsubmit={discover} class="space-y-3">
				<label class="block">
					<span class="mb-1.5 block text-sm text-muted">Homeserver</span>
					<input class="field" bind:value={server} autocomplete="url" spellcheck="false" autocapitalize="off" required disabled={busy || waitingForPopup} />
				</label>
				<button class="btn-primary w-full" disabled={busy || waitingForPopup || !server.trim()}>
					{#if busy}<span class="icon-[lucide--loader-circle] size-4 animate-spin"></span>{/if}
					{waitingForPopup ? 'Finish signing in in the popup…' : 'Continue'}
				</button>
				{#if blockedUrl}
					<button type="button" class="btn-soft w-full" onclick={openBlocked}>
						<span class="icon-[lucide--external-link] size-4"></span> Open sign-in window
					</button>
				{/if}
			</form>
		{:else}
			<form onsubmit={passwordLogin} class="space-y-3">
				<p class="text-sm text-muted">
					<span class="text-fg">{details.homeserver.replace(/^https?:\/\//, '')}</span> doesn't support OAuth sign-in, so use your password.
				</p>
				<input class="field" placeholder="Username" bind:value={username} autocomplete="username" autocapitalize="off" required />
				<input class="field" type="password" placeholder="Password" bind:value={password} autocomplete="current-password" required />
				<button class="btn-primary w-full" disabled={busy}>
					{#if busy}<span class="icon-[lucide--loader-circle] size-4 animate-spin"></span>{/if}
					Sign in
				</button>
				<button type="button" class="btn-ghost w-full" onclick={() => (details = undefined)}>Use another server</button>
			</form>
		{/if}

		{#if error}
			<p class="mt-4 rounded-md bg-danger/10 px-3 py-2 text-sm text-danger" role="alert">{error}</p>
		{/if}
	</div>
</main>
