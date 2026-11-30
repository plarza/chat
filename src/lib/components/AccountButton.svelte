<script lang="ts">
	// You, as a circle: opens settings. In the top-right corner on a wide screen, at the end of
	// the space strip on a phone. Its dot is the connection: green syncing, red trouble.
	import Avatar from './Avatar.svelte';
	import { isChatTab, session, ui } from '#lib/client/state.svelte.ts';
	import { tip } from '#lib/client/tooltip.ts';
	import { narrow } from '#lib/client/native.ts';

	let { size = 44, class: cls = '' }: { size?: number; class?: string } = $props();

	const me = $derived(session.value);
	// Your settings are open: ringed, as the gear is filled when a chat's are.
	const open = $derived(ui.pane === 'settings' && !isChatTab(ui.settingsTab));
	const status = $derived(me.sync === 'running' ? 'bg-success' : me.sync === 'offline' || me.sync === 'error' ? 'bg-danger' : 'bg-subtle');
	const label = $derived(me.sync === 'offline' ? 'Settings · offline' : me.sync === 'error' ? 'Settings · connection problem' : 'Settings');
</script>

<button
	class="flex shrink-0 rounded-full transition-[transform,box-shadow] active:scale-95 {open ? 'shadow-[0_0_0_2px_var(--color-main),0_0_0_4px_var(--color-fg)]' : ''} {cls}"
	style="width:{size}px;height:{size}px"
	aria-label={label}
	aria-pressed={open}
	use:tip={{ text: label, side: 'bottom' }}
	onclick={() => ui.openSettings('home', true)}
>
	<span class="relative flex">
		<Avatar mxc={me.avatarUrl} name={me.displayName ?? me.userId ?? '?'} id={me.userId} {size} class="shadow-[var(--shadow-float)]" />
		<span class="absolute -right-px -bottom-px rounded-full ring-2 ring-main {status}" style="width:{Math.round(size * 0.27)}px;height:{Math.round(size * 0.27)}px"></span>
		{#if me.syncing}<span class="absolute inset-[-3px] animate-spin rounded-full border-2 border-transparent border-t-subtle/60"></span>{/if}
	</span>
</button>
