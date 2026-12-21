<script lang="ts">
	import { onMount } from 'svelte';
	import { connect } from '#lib/client/bridge.ts';
	import { account, rememberedStart, session, start, warm } from '#lib/client/state.svelte.ts';
	import { startNotifications } from '#lib/client/notifications.ts';
	import Login from './Login.svelte';
	import Shell from './Shell.svelte';
	import Menu from './Menu.svelte';
	import Confirm from './Confirm.svelte';
	import Toast from './Toast.svelte';
	import { installLongPress } from '#lib/client/gestures.ts';
	import { touch, trackKeyboard } from '#lib/client/device.ts';

	let blocked = $state(false);

	onMount(() => {
		if (touch) {
			installLongPress();
			trackKeyboard();
		}
		let active = true;
		const stop = start();
		void rememberedStart();
		void connect().then((joined) => {
			if (!active) return;
			if (!joined) blocked = true;
			else startNotifications();
		}).catch((e) => {
			if (active) session.value = { status: 'error', sync: 'idle', syncing: false, error: String(e) };
		});
		return () => { active = false; stop(); };
	});
</script>

{#if blocked}
	<main class="grid h-full place-items-center p-6 text-center text-muted">
		<p>Open in another tab</p>
	</main>
{:else if session.value.status === 'ready' || (warm.value && session.value.status === 'restoring')}
	{#key account.revision}<Shell />{/key}
{:else}
	<Login />
{/if}
<Menu />
<Confirm />
<Toast />
