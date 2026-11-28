<script lang="ts">
	import { onMount } from 'svelte';
	import { connect } from '#lib/client/bridge.ts';
	import { rememberedStart, session, start, warm } from '#lib/client/state.svelte.ts';
	import { startNotifications } from '#lib/client/notifications.ts';
	import Login from './Login.svelte';
	import Shell from './Shell.svelte';
	import Menu from './Menu.svelte';
	import Confirm from './Confirm.svelte';
	import Toast from './Toast.svelte';
	import { installLongPress } from '#lib/client/gestures.ts';
	import { native, ready, reportTheme, touch } from '#lib/client/native.ts';
	import { toast } from './Toast.svelte';

	let blocked = $state(false);

	onMount(async () => {
		if (touch) installLongPress();
		// The app's window follows the page's theme, including the system's when it changes.
		matchMedia('(prefers-color-scheme: dark)').addEventListener('change', () => requestAnimationFrame(reportTheme));
		native?.on('toast', ({ text, tone }: { text: string; tone?: 'danger' }) => toast(text, tone));
		// What this device remembers is read while the worker starts; painting from it doesn't
		// wait for the SDK.
		const painted = rememberedStart();
		if (!(await connect())) {
			blocked = true;
			return;
		}
		await painted;
		start();
		startNotifications();
	});

	// Signed out: the sign-in screen is what there is to show.
	$effect(() => {
		const s = session.value.status;
		if (s !== 'booting' && s !== 'restoring' && s !== 'ready') ready();
	});
</script>

{#if blocked}
	<main class="grid h-full place-items-center p-6 text-center text-muted">
		<p>Open in another tab</p>
	</main>
{:else if session.value.status === 'ready' || (warm.value && session.value.status === 'restoring')}
	<Shell />
{:else}
	<Login />
{/if}
<Menu />
<Confirm />
<Toast />
