<script lang="ts">
	import { onMount } from 'svelte';
	import { connect } from '#lib/client/bridge.ts';
	import { session, start } from '#lib/client/state.svelte.ts';
	import Login from './Login.svelte';
	import Shell from './Shell.svelte';
	import Menu from './Menu.svelte';

	let blocked = $state(false);

	onMount(async () => {
		if (!(await connect())) {
			blocked = true;
			return;
		}
		start();
	});
</script>

{#if blocked}
	<main class="grid h-full place-items-center p-6 text-center text-muted">
		<p>Chat is open in another tab. Close it to use Chat here.</p>
	</main>
{:else if session.value.status === 'ready'}
	<Shell />
{:else}
	<Login />
{/if}
<Menu />
