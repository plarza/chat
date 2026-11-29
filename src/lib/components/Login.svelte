<script lang="ts">
	import type { LoginDetails } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { session } from '#lib/client/state.svelte.ts';
	import { native } from '#lib/client/native.ts';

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

<main class="grid h-full place-items-center bg-sidebar p-6">
	<div class="animate-fade w-full max-w-[340px]">
		{#if session.value.status === 'restoring' || session.value.status === 'booting'}
			<div class="grid place-items-center text-subtle">
				<span class="icon-[lucide--loader-circle] size-5 animate-spin"></span>
			</div>
		{:else}
			<h1 class="text-[22px] font-semibold tracking-tight">Sign in</h1>
			{#if details && !details.supportsOAuth}
				<button class="mt-1 flex items-center gap-1 text-[13px] text-muted hover:text-fg" onclick={() => ((details = undefined), (error = undefined))}>
					{details.homeserver.replace(/^https?:\/\/|\/$/g, '')}
					<span class="icon-[lucide--pencil] size-3"></span>
				</button>
			{/if}

			{#if !details || details.supportsOAuth}
				<form onsubmit={discover} class="mt-6 space-y-3">
					<label class="block">
						<span class="mb-1.5 block text-[13px] font-medium text-muted">Homeserver</span>
						<input class="field h-10" bind:value={server} autocomplete="url" spellcheck="false" autocapitalize="off" required disabled={busy || waitingForPopup} />
					</label>
					{#if waitingForPopup}
						<div class="rounded-xl bg-sunken p-3.5 text-[13.5px] text-muted" role="status">
							<p class="flex items-center gap-2 text-fg">
								<span class="icon-[lucide--loader-circle] size-4 shrink-0 animate-spin text-subtle"></span>Finish signing in in the window that opened.
							</p>
							<div class="mt-3 flex gap-2">
								<button type="button" class="btn-soft h-8 flex-1" onclick={reopen}>Show it again</button>
								<button type="button" class="btn-ghost h-8 flex-1" onclick={cancelOAuth}>Cancel</button>
							</div>
						</div>
					{:else}
						<button class="btn-primary btn-lg w-full" disabled={busy || !server.trim()}>
							{#if busy}<span class="icon-[lucide--loader-circle] size-4 animate-spin"></span>{/if}
							Continue
						</button>
					{/if}
					{#if blockedUrl}
						<button type="button" class="btn-soft btn-lg w-full" onclick={openBlocked}>
							Open sign-in window<span class="icon-[lucide--arrow-up-right] size-4 text-subtle"></span>
						</button>
					{/if}
				</form>
			{:else}
				<form onsubmit={passwordLogin} class="mt-6 space-y-3">
					<input class="field h-10" placeholder="Username" bind:value={username} autocomplete="username" autocapitalize="off" required />
					<input class="field h-10" type="password" placeholder="Password" bind:value={password} autocomplete="current-password" required />
					<button class="btn-primary btn-lg w-full" disabled={busy}>
						{#if busy}<span class="icon-[lucide--loader-circle] size-4 animate-spin"></span>{/if}
						Sign in
					</button>
				</form>
			{/if}

			{#if error}
				<p class="mt-3 flex items-start gap-1.5 text-[13px] text-danger" role="alert">
					<span class="icon-[lucide--circle-alert] mt-px size-3.5 shrink-0"></span>{error}
				</p>
			{/if}
		{/if}
	</div>
</main>
