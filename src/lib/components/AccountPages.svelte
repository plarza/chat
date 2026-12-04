<script lang="ts">
	// Your settings, one page at a time: the menu, then the page a row opens, with a way back. The
	// same pages, names, icons and order as the iPhone app's (ios/Chat/UI/Settings/SettingsView).
	import { signOut } from '#lib/client/actions.ts';
	import { crypto, session, type AccountSettingsTab } from '#lib/client/state.svelte.ts';
	import { theme } from '#lib/client/theme.svelte.ts';
	import { touch } from '#lib/client/device.ts';
	import Avatar from './Avatar.svelte';
	import MxcImage from './MxcImage.svelte';
	import { people } from '#lib/client/people.svelte.ts';
	import Settings from './Settings.svelte';
	import SettingsHeader from './SettingsHeader.svelte';
	import SettingsList from './SettingsList.svelte';

	let { tab, go, onclose, onback }: { tab: AccountSettingsTab; go: (t: AccountSettingsTab) => void; onclose?: () => void; onback?: () => void } = $props();

	const TITLES: Record<AccountSettingsTab, string> = { home: 'Settings', account: 'Account', notifications: 'Notifications', appearance: 'Appearance', emoji: 'Emoji', security: 'Security', sessions: 'Sessions', keyboard: 'Keyboard' };
	const me = $derived(session.value);
	const c = $derived(crypto.value);
	const ext = $derived(me.userId ? people.extended(me.userId) : undefined);
	const security = $derived(c.verification === 'unverified' ? 'Not verified' : c.recovery === 'incomplete' ? 'Key needed' : undefined);
	const items = $derived([
		{ id: 'notifications', label: 'Notifications', icon: 'icon-[lucide--bell]', run: () => go('notifications') },
		{ id: 'appearance', label: 'Appearance', icon: 'icon-[lucide--palette]', detail: { system: 'System', light: 'Light', dark: 'Dark' }[theme.mode], run: () => go('appearance') },
		{ id: 'emoji', label: 'Emoji', icon: 'icon-[lucide--smile]', run: () => go('emoji') },
		{ id: 'security', label: 'Security', icon: 'icon-[lucide--shield-check]', detail: security, warn: true, run: () => go('security') },
		{ id: 'sessions', label: 'Sessions', icon: 'icon-[lucide--monitor-smartphone]', run: () => go('sessions') },
		// Shortcuts are for a keyboard: not on a touch screen.
		...(touch ? [] : [{ id: 'keyboard', label: 'Keyboard', icon: 'icon-[lucide--keyboard]', run: () => go('keyboard') }]),
		{ id: 'sign-out', label: 'Sign out', icon: 'icon-[lucide--log-out]', danger: true, run: () => void signOut() }
	]);
</script>

<!-- Account opens straight onto its banner, with its back button on it. -->
{#if tab === 'account'}<div class="h-3 shrink-0"></div>{:else}<SettingsHeader title={TITLES[tab]} onback={tab === 'home' ? onback : () => go('home')} onclose={onclose} />{/if}
<div class="settings-pane scroll min-h-0 flex-1 px-4 pb-8">
	{#key tab}
		<div class="section">
			{#if tab === 'home'}
				<!-- You, as others see you: your banner if you've set one, picture and name. Opens Account. -->
				<button class="profile" onclick={() => go('account')}>
					{#if ext?.banner}<span class="strip"><MxcImage mxc={ext.banner} size={600} class="size-full object-cover" /></span>{/if}
					<span class="flex items-center gap-3.5 p-4 {ext?.banner ? 'pt-3' : ''}">
						<span class="pic {ext?.banner ? 'over' : ''}"><Avatar mxc={me.avatarUrl} name={me.displayName ?? me.userId ?? '?'} id={me.userId} size={60} /></span>
						<!-- The chevron centred on the name and address, as a row's is on its row. -->
						<span class="flex min-w-0 flex-1 items-center gap-3.5 {ext?.banner ? 'self-end' : ''}">
							<span class="min-w-0 flex-1 text-left">
								<span class="block truncate text-[21px] leading-tight font-bold tracking-[-0.025em]">{me.displayName ?? me.userId}</span>
								<span class="mt-0.5 block truncate text-[14.5px] text-subtle">{me.userId}</span>
							</span>
							<span class="icon-[lucide--chevron-right] size-5 shrink-0 text-subtle"></span>
						</span>
					</span>
				</button>
				<div class="mt-5"><SettingsList {items} /></div>
			{:else}
				<Settings {tab} onback={() => go('home')} />
			{/if}
		</div>
	{/key}
</div>

<style>
	/* The card's colour, solid: the picture's ring is cut in the same, over the banner and under it. A
	   see-through hover tint showed the banner through the ring's top half and not its bottom. */
	.profile {
		--card: var(--color-sunken);
		display: block;
		width: 100%;
		overflow: hidden;
		border-radius: 26px;
		background: var(--card);
		transition: background-color 100ms, transform 120ms var(--ease-snap);
	}
	@media (hover: hover) {
		.profile:hover {
			--card: color-mix(in oklab, var(--color-sunken), var(--color-fg) 7%);
		}
	}
	.profile:active {
		transform: scale(0.985);
	}
	.strip {
		display: block;
		height: 72px;
	}
	.pic {
		display: block;
		flex-shrink: 0;
		border-radius: 999px;
	}
	/* Over the banner's edge, cut out by a ring of the card's own colour; the row starts a gap below
	   the banner (so the name isn't wedged against it) and the picture reaches back up over it. */
	.pic.over {
		margin-top: calc(-28px - var(--spacing) * 3);
		padding: 4px;
		margin-left: -4px;
		background: var(--card);
		transition: background-color 100ms;
	}
</style>
