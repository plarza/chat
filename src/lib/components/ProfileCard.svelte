<script lang="ts" module>
	interface Open {
		userId: string;
		roomId?: string;
		/** The element clicked: the card opens beside it. */
		anchor: DOMRect;
	}
	export const profileCard = $state<{ open?: Open }>({});

	/** Show someone's profile card next to what was clicked. */
	export function openProfile(e: MouseEvent, userId: string, roomId?: string) {
		e.preventDefault();
		e.stopPropagation();
		profileCard.open = { userId, roomId, anchor: (e.currentTarget as HTMLElement).getBoundingClientRect() };
	}
</script>

<script lang="ts">
	import { vanish } from '#lib/client/motion.ts';
	import { narrow } from '#lib/client/native.ts';
	import type { Member } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { composerFor } from '#lib/client/compose.svelte.ts';
	import { session, shortName, ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import { membersOf } from './Composer.svelte';
	import { lightbox } from './Lightbox.svelte';
	import { verifyUser } from './Verification.svelte';
	import { toast } from './Toast.svelte';
	import { banMember, ignoreUser, removeMember, unignoreUser } from '#lib/client/actions.ts';
	import { nameColor, people } from '#lib/client/people.svelte.ts';
	import MxcImage from './MxcImage.svelte';

	interface Action {
		label: string;
		icon: string;
		danger?: boolean;
		/** One of the card's big buttons, rather than a row under them. */
		primary?: boolean;
		run: () => unknown;
	}

	let el = $state<HTMLDivElement>();
	let pos = $state({ x: -9999, y: 0 });
	let member = $state<Member>();
	let profile = $state<{ displayName?: string; avatarUrl?: string }>();
	let perms = $state({ canKick: false, canBan: false });
	let focused = $state(-1);

	const o = $derived(profileCard.open);
	const me = $derived(o?.userId === session.value.userId);
	const name = $derived(member?.displayName ?? profile?.displayName ?? (o ? shortName(o.userId) : ''));
	const avatar = $derived(member?.avatarUrl ?? profile?.avatarUrl);
	const ext = $derived(o ? people.extended(o.userId) : undefined);
	const presence = $derived(o ? people.presence(o.userId) : undefined);

	$effect(() => {
		const open = o;
		member = undefined;
		profile = undefined;
		perms = { canKick: false, canBan: false };
		if (!open) return;
		let live = true;
		if (open.roomId) {
			membersOf(open.roomId).then((list) => live && (member = list.find((m) => m.userId === open.userId)));
			sdk.permissions(open.roomId).then((p) => live && (perms = p)).catch(() => {});
		}
		sdk.profile(open.userId).then((p) => live && (profile = p)).catch(() => {});
		return () => (live = false);
	});

	// Beside the anchor, kept inside the viewport: placed again whenever the card grows (its
	// actions arrive after it opens). Its layout size, not its rect: it opens mid-scale.
	$effect(() => {
		if (!o || !el) return;
		const card = el;
		const a = o.anchor;
		const place = () => {
			const w = card.offsetWidth;
			const h = card.offsetHeight;
			const right = a.right + 8 + w <= innerWidth - 8;
			pos = {
				x: right ? a.right + 8 : Math.max(8, a.left - w - 8),
				y: Math.max(8, Math.min(a.top, innerHeight - h - 8))
			};
		};
		place();
		const ro = new ResizeObserver(place);
		ro.observe(card);
		focused = -1;
		card.focus();
		return () => ro.disconnect();
	});

	const close = () => (profileCard.open = undefined);
	// On a phone it's a sheet from the bottom, over a dimmed screen: a card beside a finger covers the chat.
	const sheet = $derived(!!o && narrow());

	async function dm(userId: string) {
		const existing = await sdk.dmRoom(userId);
		const id = existing ?? (await sdk.createRoom({ isPublic: false, encrypted: true, invite: [userId], isDm: true }));
		ui.open(id, { place: 'chats' });
	}

	const actions = $derived.by((): Action[] => {
		if (!o) return [];
		const { userId, roomId } = o;
		const list: Action[] = [];
		if (me) list.push({ label: 'Edit profile', icon: 'icon-[lucide--pencil]', primary: true, run: () => ui.openSettings('account') });
		else list.push({ label: 'Message', icon: 'icon-[lucide--message-circle]', primary: true, run: () => dm(userId) });
		if (roomId && !me) list.push({ label: 'Mention', icon: 'icon-[lucide--at-sign]', primary: true, run: () => composerFor(roomId).mention(userId, name) });
		if (!me) list.push({ label: 'Verify', icon: 'icon-[lucide--shield-check]', run: () => verifyUser(userId) });
		list.push({ label: 'Copy user ID', icon: 'icon-[lucide--copy]', run: () => navigator.clipboard.writeText(userId).then(() => toast('Copied')) });
		if (!me && people.ignored.includes(userId)) list.push({ label: 'Unignore', icon: 'icon-[lucide--eye]', run: () => unignoreUser(userId, roomId) });
		else if (!me) list.push({ label: 'Ignore', icon: 'icon-[lucide--eye-off]', run: () => ignoreUser(userId, roomId) });
		if (roomId && !me && perms.canKick && member?.membership === 'join')
			list.push({ label: 'Remove from room', icon: 'icon-[lucide--user-minus]', danger: true, run: () => removeMember(roomId, userId) });
		if (roomId && !me && perms.canBan) list.push({ label: 'Ban', icon: 'icon-[lucide--ban]', danger: true, run: () => banMember(roomId, userId) });
		return list;
	});

	function run(a: Action) {
		close();
		Promise.resolve(a.run()).catch((e) => toast((e as Error).message, 'danger'));
	}

	function onkeydown(e: KeyboardEvent) {
		if (e.metaKey || e.ctrlKey || e.altKey) return;
		if (e.key === 'Escape') close();
		else if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
			e.preventDefault();
			focused = (focused + (e.key === 'ArrowDown' ? 1 : actions.length - 1)) % actions.length;
		} else if (e.key === 'Enter' && actions[focused]) run(actions[focused]);
	}

	function viewAvatar() {
		if (!avatar) return;
		lightbox.open = { source: JSON.stringify({ url: avatar }), filename: name };
		close();
	}
</script>

<svelte:window onresize={close} />

{#if o}
	<!-- svelte-ignore a11y_no_static_element_interactions -->
	<div class="fixed inset-0 z-40 {sheet ? 'animate-backdrop bg-black/40' : ''}" onpointerdown={close} oncontextmenu={(e) => (e.preventDefault(), close())}></div>
	<div bind:this={el} out:vanish class="card fixed z-40 overflow-hidden outline-none {sheet ? 'sheet animate-sheet inset-x-0 bottom-0 bg-float' : 'floating animate-pop w-[300px] rounded-[26px]'}" style="{sheet ? '' : `left:${pos.x}px;top:${pos.y}px`}" role="dialog" aria-label={name} tabindex="-1" {onkeydown}>
		{#if sheet}<span class="grabber" aria-hidden="true"></span>{/if}
		<!-- Their banner, only if they've set one. -->
		{#if ext?.banner}<div class="banner"><MxcImage mxc={ext.banner} size={600} class="size-full object-cover" /></div>{/if}
		<button class="pic {ext?.banner ? 'over' : ''}" aria-label="View picture" disabled={!avatar} onclick={viewAvatar}>
			<Avatar mxc={avatar} {name} id={o.userId} size={76} presenceOf={o.userId} ring="ring-float" />
		</button>
		<div class="px-4 pt-2">
			<p class="truncate text-[22px] leading-tight font-bold tracking-[-0.025em]" style="color:{ext?.color ? nameColor(o.userId, ext) : 'var(--color-fg)'}">{name}</p>
			<p class="mt-0.5 flex items-center gap-1.5 truncate text-[14px] text-subtle">
				{#if presence === 'online' || presence === 'unavailable'}<span class="size-2 shrink-0 rounded-full {presence === 'online' ? 'bg-success' : 'bg-warning'}"></span><span class="font-medium text-muted">{presence === 'online' ? 'Online' : 'Away'}</span><span>·</span>{/if}<span class="truncate">{o.userId}</span>
			</p>
		</div>
		<div class="flex gap-2 px-4 pt-4 pb-1.5">
			{#each actions as a, i (a.label)}
				{#if a.primary}
					<button
						class="big {i === 0 ? 'first' : ''} {focused === i ? 'on' : ''}"
						onclick={() => run(a)}
						onpointerenter={() => (focused = i)}
						onpointerleave={() => (focused = -1)}><span class="{a.icon} size-[17px]"></span>{a.label}</button
					>
				{/if}
			{/each}
		</div>
		<div class="px-1 pt-1 pb-1.5 {sheet ? 'pb-[max(16px,calc(env(safe-area-inset-bottom)+8px))]' : ''}">
			{#each actions as a, i (a.label)}
				{#if !a.primary}
					{#if a.danger && !actions[i - 1]?.danger}<div class="mx-2.5 my-1 h-px bg-line"></div>{/if}
					<button
						class="flex w-full items-center gap-3 rounded-[16px] px-3 text-left {sheet ? 'h-12 text-[16px]' : 'h-10 text-[14.5px]'} transition-colors duration-75 {a.danger ? 'text-danger' : 'text-fg'} {focused === i ? (a.danger ? 'bg-danger/10' : 'bg-hover') : ''}"
						onclick={() => run(a)}
						onpointerenter={() => (focused = i)}
						onpointerleave={() => (focused = -1)}
					>
						<span class="{a.icon} size-[17px] shrink-0 {a.danger ? '' : 'text-muted'}"></span>{a.label}
					</button>
				{/if}
			{/each}
		</div>
	</div>
{/if}

<style>
	.sheet {
		border-radius: 28px 28px 0 0;
		box-shadow: 0 -8px 32px oklch(0 0 0 / 0.18);
	}
	/* In a sheet the banner runs to its edges, under the grabber. */
	.sheet .banner {
		height: 112px;
	}
	.grabber {
		position: absolute;
		top: 6px;
		left: 50%;
		z-index: 1;
		width: 36px;
		height: 5px;
		margin-left: -18px;
		border-radius: 999px;
		background: color-mix(in oklab, var(--color-fg) 22%, transparent);
	}
	.sheet .pic {
		margin-top: 24px;
	}
	/* Over the banner's edge, cut out by a ring of the card's own colour. */
	.pic.over,
	.sheet .pic.over {
		margin-top: -44px;
	}
	.banner {
		height: 92px;
		background: var(--color-sunken);
	}
	.pic {
		display: flex;
		width: fit-content;
		margin: 12px 0 0 12px;
		padding: 4px;
		border-radius: 999px;
		background: var(--color-float);
		transition: transform 120ms var(--ease-snap);
	}
	.pic:enabled:active {
		transform: scale(0.95);
	}
	.pic:disabled {
		cursor: default;
	}
	.big {
		display: flex;
		height: 42px;
		flex: 1;
		align-items: center;
		justify-content: center;
		gap: 7px;
		border-radius: 999px;
		background: var(--color-sunken);
		font-size: 14.5px;
		font-weight: 600;
		transition: background-color 100ms, transform 120ms var(--ease-snap);
	}
	.big.on {
		background: var(--color-active);
	}
	/* The first is what you came for: filled. */
	.big.first {
		background: var(--color-fg);
		color: var(--color-main);
	}
	.big.first.on {
		background: color-mix(in oklab, var(--color-fg) 86%, var(--color-main));
	}
	.big:active {
		transform: scale(0.96);
	}
</style>
