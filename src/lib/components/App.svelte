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
	import { touch, trackKeyboard } from '#lib/client/device.ts';

	let blocked = $state(false);

	onMount(async () => {
		if (touch) {
			installLongPress();
			trackKeyboard();
		}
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
