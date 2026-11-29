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

	async function dm(userId: string) {
		const existing = await sdk.dmRoom(userId);
		const id = existing ?? (await sdk.createRoom({ isPublic: false, encrypted: true, invite: [userId], isDm: true }));
		ui.open(id, { place: 'chats' });
	}

	const actions = $derived.by((): Action[] => {
		if (!o) return [];
		const { userId, roomId } = o;
		const list: Action[] = [];
		if (me) list.push({ label: 'Edit profile', icon: 'icon-[lucide--pencil]', run: () => (ui.roomId ? ui.openSettings('account') : (ui.settings = 'account')) });
		else list.push({ label: 'Message', icon: 'icon-[lucide--message-circle]', run: () => dm(userId) });
		if (roomId && !me) list.push({ label: 'Mention', icon: 'icon-[lucide--at-sign]', run: () => composerFor(roomId).mention(userId, name) });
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
	<div class="fixed inset-0 z-40" onpointerdown={close} oncontextmenu={(e) => (e.preventDefault(), close())}></div>
	<div bind:this={el} out:vanish class="floating animate-pop fixed z-40 w-72 overflow-hidden rounded-[20px] outline-none" style="left:{pos.x}px;top:{pos.y}px" role="dialog" aria-label={name} tabindex="-1" {onkeydown}>
		{#if ext?.banner}<MxcImage mxc={ext.banner} size={600} class="block h-20 w-full object-cover" />{/if}
		<div class="flex items-center gap-3 p-3.5 pb-2.5">
			<button class="flex shrink-0 rounded-full transition-opacity enabled:hover:opacity-85 disabled:cursor-default {ext?.banner ? '-mt-8 ring-4 ring-float' : ''}" aria-label="View avatar" disabled={!avatar} onclick={viewAvatar}>
				<Avatar mxc={avatar} {name} id={o.userId} size={ext?.banner ? 56 : 40} presenceOf={o.userId} ring="ring-float" />
			</button>
			<div class="min-w-0 {ext?.banner ? 'self-end' : ''}">
				<p class="truncate text-[15px] font-semibold" style="color:{ext?.color ? nameColor(o.userId, ext) : 'var(--color-fg)'}">{name}</p>
				<p class="truncate text-[13px] text-muted">{o.userId}</p>
			</div>
		</div>
		<div class="mx-3.5 h-px bg-line"></div>
		<div class="p-1.5">
			{#each actions as a, i (a.label)}
				{#if a.danger && !actions[i - 1]?.danger}<div class="mx-2 my-1 h-px bg-line"></div>{/if}
				<button
					class="flex h-9 w-full items-center gap-2.5 rounded-[14px] px-2.5 text-left text-[14px] transition-colors duration-75 {a.danger ? 'text-danger' : 'text-fg'} {focused === i ? (a.danger ? 'bg-danger/10' : 'bg-hover') : ''}"
					onclick={() => run(a)}
					onpointerenter={() => (focused = i)}
					onpointerleave={() => (focused = -1)}
				>
					<span class="{a.icon} size-4 shrink-0 {a.danger ? '' : 'text-muted'}"></span>{a.label}
				</button>
			{/each}
		</div>
	</div>
{/if}
