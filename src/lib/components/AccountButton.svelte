<script lang="ts">
	import { fromAction } from 'svelte/attachments';
	// You, as a circle at the end of the space strip, over the +: opens your settings in the
	// sidebar, in place of the chats. Its dot is the connection: green syncing, red trouble.
	import Avatar from './Avatar.svelte';
	import { session, ui } from '#lib/client/state.svelte.ts';
	import { tip } from '#lib/client/tooltip.ts';

	let { size = 44, class: cls = '' }: { size?: number; class?: string } = $props();

	const me = $derived(session.value);
	// Your settings are open: ringed, as the gear is filled when a chat's are.
	const open = $derived(!!ui.account);
	const status = $derived(me.sync === 'running' ? 'bg-success' : me.sync === 'offline' || me.sync === 'error' ? 'bg-danger' : 'bg-subtle');
	const label = $derived((open ? 'Close settings' : 'Settings') + (me.sync === 'offline' ? ' · offline' : me.sync === 'error' ? ' · connection problem' : ''));
</script>

<button
	class="flex shrink-0 rounded-full transition-[transform,box-shadow] active:scale-95 {open ? 'shadow-[0_0_0_2px_var(--color-sidebar),0_0_0_4px_var(--color-fg)]' : ''} {cls}"
	style="width:{size}px;height:{size}px"
	aria-label={label}
	aria-pressed={open}
	{@attach fromAction(tip, () => ({ text: label, side: 'bottom' as const }))}
	onclick={() => ui.openSettings('home', true)}
>
	<span class="relative flex">
		<Avatar mxc={me.avatarUrl} name={me.displayName ?? me.userId ?? '?'} id={me.userId} {size} class="shadow-[var(--shadow-float)]" />
		{#if me.syncing}<span class="absolute inset-[-3px] animate-spin rounded-full border-2 border-transparent border-t-subtle/60"></span>{/if}
		<!-- After the spinner, so the dot is drawn over it. -->
		<span class="absolute -right-px -bottom-px rounded-full ring-2 ring-sidebar {status}" style="width:{Math.round(size * 0.27)}px;height:{Math.round(size * 0.27)}px"></span>
	</span>
</button>
