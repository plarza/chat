<script lang="ts">
	import { type MenuItem, openMenu, showTip, tip, toast } from '#ui';
	import { held } from '#lib/client/keys.svelte.ts';
	import type { TEvent } from '#lib/protocol.ts';
	import { untrack, type Component } from 'svelte';
	import { haptic, touch } from '#lib/client/device.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { canEdit, composerFor, wordsOf } from '#lib/client/compose.svelte.ts';
	import { fullTime, stamp, time } from '#lib/client/format.ts';
	import { rooms, shortName, ui, session } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import Media from './Media.svelte';
	import { joined } from '#lib/client/timeline-rows.ts';
	import MessageBody from './MessageBody.svelte';
	import { pickEmoji } from './EmojiPicker.svelte';
	import { openMessageDialog } from './MessageDialogs.svelte';
	import { download } from '#lib/client/media.ts';
	import { layout, prefs } from '#lib/client/prefs.svelte.ts';
	import { nameColor, people } from '#lib/client/people.svelte.ts';
	import MxcImage from './MxcImage.svelte';
	import { openProfile } from './ProfileCard.svelte';
	import { deleteMessage } from '#lib/client/actions.ts';
	import Thumb from './Thumb.svelte';
	import LinkPreview, { previewableLink } from './LinkPreview.svelte';
	import { reactions } from '#lib/client/reactions.svelte.ts';

	let {
		item: given,
		photos,
		grouped,
		roomId,
		threadRoot,
		highlight = false,
		tail = true,
		gap = false
	}: { item: TEvent; /** Sent together, `item` first: shown as one. */ photos?: TEvent[]; grouped: boolean; roomId: string; threadRoot?: string; highlight?: boolean; tail?: boolean; gap?: boolean } = $props();
	const item = $derived(photos ? joined(photos) : given);
	/** Of photos sent together, the one under the pointer: what's done is done to it. */
	let over = $state(0);
	const at = $derived(photos?.[over] ?? item);
	/** It names you: tinted, so it's found again. */
	const forYou = $derived(!item.isOwn && item.content.type === 'text' && !!session.value.userId && !!item.content.mentions?.includes(session.value.userId));

	const c = $derived(item.content);
	const name = $derived(item.senderName ?? shortName(item.senderId));
	const isNotice = $derived(c.type === 'notice' || c.type === 'call');
	const composer = $derived(composerFor(roomId, threadRoot));
	/** Being replied to or edited in the composer: marked, so you can see which. */
	const acting = $derived(composer.editing?.id === item.id || composer.replyTo?.id === item.id);
	// Pinned messages are for reading back: no reacting from there.
	const pinnedView = $derived(threadRoot === 'pinned');
	const canReact = $derived(!!item.eventId && c.type !== 'redacted' && !isNotice && !pinnedView);

	// A message you've just sent rises into place; one already there when the room opens doesn't.
	const sent = untrack(() => given.isOwn && given.isLocal && (!given.send || given.send.state === 'sending'));
	// Someone else's message arriving while you watch fades up; history, loaded or paged in, doesn't.
	const arrived = untrack(() => !given.isOwn && Date.now() - given.ts < 4000);
	/** The reaction you just pressed, which pops. */
	let popped = $state<string>();

	function react(key: string, to = at) {
		popped = key;
		setTimeout(() => popped === key && (popped = undefined), 400);
		sdk.react({ roomId, threadRoot, itemId: to.id, key }).catch((e) => toast(e.message, { tone: 'danger' }));
	}

	/** Everything you can do to this message. `instant`: Delete doesn't ask first (Shift held). */
	function actions(instant = false): MenuItem[] {
		const c = at.content;
		// In groups: answering it, doing something with it, copying it.
		const answer: MenuItem[] = [];
		const act: MenuItem[] = [];
		const copy: MenuItem[] = [];
		if (at.canReply) answer.push({ label: 'Reply', icon: 'icon-[lucide--reply]', run: () => composer.reply(at) });
		if (!threadRoot && at.eventId && !isNotice) answer.push({ label: 'Reply in thread', icon: 'icon-[lucide--messages-square]', run: () => ui.openThread(at.eventId) });
		if (canEdit(at)) act.push({ label: 'Edit', icon: 'icon-[lucide--pencil]', run: () => composer.edit(at) });
		if (at.eventId && !isNotice && c.type !== 'redacted') {
			const pinned = rooms.get(roomId)?.pinned.includes(at.eventId) ?? false;
			const eventId = at.eventId;
			act.push({
				label: pinned ? 'Unpin' : 'Pin',
				icon: pinned ? 'icon-[lucide--pin-off]' : 'icon-[lucide--pin]',
				run: () => sdk.pin({ roomId, eventId, pinned: !pinned }).catch((e) => toast(e.message, { tone: 'danger' }))
			});
		}
		const target = at.eventId ? { roomId, threadRoot, eventId: at.eventId } : undefined;
		if (target && (c.type === 'text' || c.type === 'media' || c.type === 'location')) act.push({ label: 'Forward', icon: 'icon-[lucide--forward]', run: () => openMessageDialog('forward', target) });
		if (c.type === 'media') act.push({ label: 'Download', icon: 'icon-[lucide--download]', run: () => download(c.media.source, c.filename, c.media.mimetype) });
		const words = wordsOf(c);
		if (words !== undefined) copy.push({ label: 'Copy text', icon: 'icon-[lucide--copy]', run: () => navigator.clipboard.writeText(words) });
		if (at.eventId) copy.push({ label: 'Copy link', icon: 'icon-[lucide--link]', run: async () => navigator.clipboard.writeText(await sdk.permalink({ roomId, eventId: at.eventId })) });
		if (target) copy.push({ label: 'View source', icon: 'icon-[lucide--code-xml]', run: () => openMessageDialog('source', target) });
		const items: MenuItem[] = [answer, act, copy].filter((g) => g.length).flatMap((g, i) => g.map((it, j) => (i > 0 && j === 0 ? { ...it, divided: true } : it)));
		if (target && !at.isOwn && c.type !== 'redacted') items.push({ label: 'Report', icon: 'icon-[lucide--flag]', danger: true, divided: true, run: () => openMessageDialog('report', target) });
		if (at.send?.state === 'failed') items.push({ label: 'Retry sending', icon: 'icon-[lucide--rotate-cw]', run: () => sdk.retrySend({ roomId, threadRoot, itemId: at.id }) });
		if (c.type !== 'redacted' && (at.isOwn || canRedactOther)) {
			items.push({
				label: at.isLocal && at.send?.state !== 'sent' ? 'Cancel sending' : 'Delete',
				icon: 'icon-[lucide--trash-2]',
				danger: true,
				divided: !items.some((i) => i.danger),
				run: () =>
					at.isLocal && at.send?.state !== 'sent' || instant
						? sdk.redact({ roomId, threadRoot, itemId: at.id }).catch((e) => toast(e.message, { tone: 'danger' }))
						: deleteMessage({ roomId, threadRoot, itemId: at.id })
			});
		}
		return items;
	}

	/** A custom emoji where the menu draws an icon. */
	const emote = (mxc: string) => ((at: Parameters<typeof MxcImage>[0]) => MxcImage(at, { mxc, size: 64, class: 'size-[1.15em] object-contain' })) as Component;

	function more(e: MouseEvent) {
		const items = actions();
		// Where it was: the toolbar holding it may be gone by the time a picker opens from the menu.
		const place = (e.currentTarget instanceof HTMLElement ? e.currentTarget : (e.target as HTMLElement)).getBoundingClientRect();
		const anchor = { getBoundingClientRect: () => place } as HTMLElement;
		const mine = new Set(at.reactions.filter((r) => r.mine).map((r) => r.key));
		const quick = canReact && [
			...reactions.list.map((key) => ({ label: `React ${key}`, glyph: key.startsWith('mxc://') ? emote(key) : key, checked: mine.has(key), run: () => (haptic(), react(key)) })),
			{ label: 'More reactions', glyph: 'icon-[lucide--smile-plus]', quiet: true, run: () => pickEmoji(anchor, (key) => react(key), { roomId }) }
		];
		// From the toolbar's button too it goes by place: the button leaves with the pointer.
		openMenu(e.type === 'contextmenu' ? e : new MouseEvent('contextmenu', { clientX: place.left, clientY: place.bottom + 4 }), items, { quick: quick || undefined, label: 'Message' });
	}

	// The hover toolbar is only built while it can be seen: a long history is hundreds of
	// messages, and it was a fifth of every message's elements, hidden.
	let hovered = $state(false);
	/** Too near the top for the toolbar above it (under the room's floating buttons, or cut off): it goes below. */
	let low = $state(false);
	function enter(e: PointerEvent | FocusEvent) {
		if (e instanceof PointerEvent && e.pointerType === 'touch') return;
		low = (e.currentTarget as HTMLElement).getBoundingClientRect().top < 64;
		hovered = true;
		loadPermissions();
	}
	function leave(e: PointerEvent | FocusEvent) {
		const el = e.currentTarget as HTMLElement;
		if (e instanceof FocusEvent ? el.contains(e.relatedTarget as Node) : el.contains(document.activeElement)) return;
		hovered = false;
	}

	let canRedactOther = $state(false);
	function loadPermissions() {
		if (!item.isOwn) sdk.permissions(roomId).then((p) => (canRedactOther = p.canRedactOther)).catch(() => {});
	}

	function jumpTo(eventId: string) {
		if (!threadRoot) return ui.jump(roomId, eventId);
		const el = document.querySelector(`[data-event-id="${CSS.escape(eventId)}"]`);
		if (el) {
			el.scrollIntoView({ block: 'center', behavior: 'smooth' });
			el.classList.add('flash');
			setTimeout(() => el.classList.remove('flash'), 1200);
		}
	}

	const previewLink = $derived.by(() => {
		if (c.type !== 'text' || !prefs.linkPreviews || item.send?.state === 'failed') return undefined;
		if (rooms.get(roomId)?.isEncrypted && !prefs.linkPreviewsEncrypted) return undefined;
		return previewableLink(c.body);
	});

	const receipts = $derived(item.readBy.slice(0, 5));
	const memberAvatar = (userId: string) => people.member(roomId, userId);
	const nameOf = (userId: string) => people.member(roomId, userId)?.displayName ?? shortName(userId);
	const readText = $derived(
		item.readBy.length ? `Seen by\n${item.readBy.map((r) => `${nameOf(r.userId)}  ${r.ts ? stamp(r.ts) : ''}`).join('\n')}` : ''
	);
	// A name is only coloured if its owner chose a colour; otherwise it's plain text.
	const color = $derived(nameColor(people.extended(item.senderId)));
	const replyColor = $derived(item.replyTo?.state === 'ready' && item.replyTo.senderId ? nameColor(people.extended(item.replyTo.senderId)) : undefined);
</script>

{#snippet grid(photos: TEvent[])}
	{const columns = $derived(photos.length > 6 ? 3 : 2)}
	{const lead = $derived(photos.length % columns)}
	<div class="grid w-[min(420px,70vw)] max-w-full grid-cols-6 gap-[3px]" role="group" aria-label="{photos.length} photos">
		{#each photos as p, i (p.id)}
			{#if p.content.type === 'media'}
				<!-- svelte-ignore a11y_no_static_element_interactions -->
				<div class="relative overflow-hidden rounded-[18px] {i < lead ? (lead === 1 ? 'aspect-video' : 'aspect-[3/2]') : 'aspect-square'} {over === i && hovered ? 'brightness-95' : ''}" style="grid-column: span {6 / (i < lead ? lead : columns)}"
					onpointerenter={() => (over = i)} onfocusin={() => (over = i)} ontouchstartcapture={() => (over = i)}>
					<Media cell content={p.content} progress={p.send?.state === 'sending' ? p.send.progress : undefined} from={{ id: p.senderId, name, avatar: p.senderAvatar, ts: p.ts }} />
				</div>
			{/if}
		{/each}
	</div>
{/snippet}

{#snippet content()}
	<div class={item.send && item.send.state !== 'sent' ? (item.send.state === 'failed' ? 'text-danger' : 'opacity-55') : ''}>
		{#if c.type === 'text'}
			<MessageBody body={c.body} html={c.html} jumbo={item.jumbo} emote={c.kind === 'emote' ? name : undefined} edited={item.edited} />
			{#if previewLink}
				{#key previewLink}<LinkPreview url={previewLink} />{/key}
			{/if}
		{:else if c.type === 'media'}
			{#if c.caption}<MessageBody body={c.caption} html={c.captionHtml} edited={item.edited} />{/if}
			{#if photos}<div class="mt-1">{@render grid(photos)}</div>{:else}{#key c.media.source}
				<Media content={c} progress={item.send?.state === 'sending' ? item.send.progress : undefined} from={{ id: item.senderId, name, avatar: item.senderAvatar, ts: item.ts }} />
			{/key}{/if}
		{:else if c.type === 'redacted'}
			<p class="flex items-center gap-1.5 text-[14px] text-subtle italic"><span class="icon-[lucide--ban] size-3.5"></span>Deleted</p>
		{:else if c.type === 'utd'}
			<p class="flex items-center gap-1.5 text-[14px] text-subtle italic"><span class="icon-[lucide--lock] size-3.5"></span>{c.cause}</p>
		{:else if c.type === 'location'}
			<a
				class="mt-1 inline-flex h-8 items-center gap-2 rounded-full bg-sunken pr-3.5 pl-3 text-[13px] font-medium text-fg transition-colors hover:bg-active"
				href={`https://www.openstreetmap.org/?mlat=${c.geoUri.slice(4).split(',')[0]}&mlon=${c.geoUri.slice(4).split(',')[1]?.split(';')[0]}`}
				target="_blank"
				rel="noreferrer"
			>
				<span class="icon-[lucide--map-pin] size-4 text-muted"></span>{c.body || 'Location'}
			</a>
		{:else if c.type === 'poll'}
			{const total = $derived(c.answers.reduce((n, x) => n + x.votes, 0))}
			<div class="mt-1.5 w-full max-w-[400px] rounded-[22px] bg-sunken p-3.5">
				<p class="mb-3 px-4 font-semibold">{c.question}</p>
				<div class="space-y-1.5">
					{#each c.answers as a (a.id)}
						<button
							class="press relative block h-10 w-full overflow-hidden rounded-full bg-main px-4 text-left text-[14px] transition-colors hover:bg-hover disabled:hover:bg-main"
							disabled={c.ended}
							onclick={() => item.eventId && sdk.pollVote({ roomId, pollId: item.eventId, answers: [a.id] })}
						>
							<span class="absolute inset-0 origin-left bg-accent-soft transition-transform duration-500 ease-[cubic-bezier(0.2,0.9,0.3,1)]" style="transform:scaleX({total ? a.votes / total : 0})"></span>
							<span class="relative flex items-center justify-between gap-3"><span class="flex min-w-0 items-center gap-1.5"><span class="truncate">{a.text}</span>{#if a.mine}<span class="icon-[lucide--check] size-4 shrink-0 text-accent" aria-label="Your vote"></span>{/if}</span><span class="text-[13px] text-subtle tabular-nums">{a.votes}</span></span>
						</button>
					{/each}
				</div>
				{#if c.ended}<p class="mt-2 text-xs text-subtle">Ended</p>{/if}
			</div>
		{:else}
			<p class="text-[14px] text-subtle italic">Unsupported</p>
		{/if}
	</div>
{/snippet}

{#snippet failedLine()}
	{#if item.send?.state === 'failed'}
		<p class="mt-1 flex items-center gap-3 text-xs text-danger">
			<span class="flex items-center gap-1" title={item.send.error}><span class="icon-[lucide--circle-alert] size-3.5"></span>Not sent</span>
			<button class="font-medium hover:underline" onclick={() => sdk.retrySend({ roomId, threadRoot, itemId: item.id })}>Retry</button>
			<button class="font-medium text-muted hover:underline" onclick={() => sdk.redact({ roomId, threadRoot, itemId: item.id })}>Discard</button>
		</p>
	{/if}
{/snippet}

{#snippet reactionRow()}
	{#if item.reactions.length}
		<div class="mt-1.5 flex flex-wrap items-center gap-1 select-none">
			{#each item.reactions as r (r.key)}
				<button
					class="hit press flex h-7 items-center gap-1.5 rounded-full border pr-2.5 pl-2 transition-colors {r.mine ? 'border-accent/50 bg-accent-soft' : 'border-line bg-main hover:border-line-strong'}"
					{@attach touch ? undefined : tip(r.senders.map(nameOf).join(', '))}
					aria-label="{r.key.startsWith('mxc://') ? 'Custom emoji' : r.key} {r.count}: {r.senders.map(nameOf).join(', ')}"
					aria-pressed={r.mine}
					oncontextmenu={(e) => (e.preventDefault(), e.stopPropagation(), showTip(e.currentTarget, r.senders.map(nameOf).join(', ')))}
					onclick={() => react(r.key, photos?.find((p) => p.reactions.some((x) => x.key === r.key && x.mine)) ?? photos?.find((p) => p.reactions.some((x) => x.key === r.key)) ?? item)}
				>
					{#if r.key.startsWith('mxc://')}
						<MxcImage mxc={r.key} size={32} class="size-5 object-contain {popped === r.key ? 'animate-react' : ''}" />
					{:else}
						<span class="text-base leading-none {popped === r.key ? 'animate-react' : ''}">{r.key}</span>
					{/if}
					<span class="text-[13px] font-medium tabular-nums {r.mine ? 'text-accent' : 'text-muted'}">{r.count}</span>
				</button>
			{/each}
			{#if canReact}
			<button class="grid h-7 w-9 place-items-center rounded-full text-subtle opacity-0 transition-opacity group-hover:opacity-100 focus-visible:opacity-100 hover:bg-hover hover:text-fg pointer-coarse:hidden" {@attach tip('Add reaction')} aria-label="Add reaction" onclick={(e) => pickEmoji(e.currentTarget, (key) => react(key), { roomId })}>
					<span class="icon-[lucide--smile-plus] size-4"></span>
				</button>
			{/if}
		</div>
	{/if}
{/snippet}

{#snippet threadChip()}
	{#if item.thread && !threadRoot}
		<button class="mt-1.5 flex h-8 max-w-full items-center gap-2 rounded-full pr-2.5 pl-3 text-left text-[13px] shadow-[inset_0_0_0_1px_var(--color-line-strong)] transition-colors hover:bg-hover" onclick={() => ui.openThread(item.eventId)}>
			<span class="icon-[lucide--messages-square] size-3.5 shrink-0 text-muted"></span>
			<span class="shrink-0 font-semibold text-fg">{item.thread.count > 0 ? `${item.thread.count} ${item.thread.count === 1 ? 'reply' : 'replies'}` : 'Thread'}</span>
			{#if item.thread.latest?.state === 'ready'}
				<span class="truncate text-muted"><span class="text-fg/80">{item.thread.latest.senderName ?? shortName(item.thread.latest.senderId ?? '')}</span> {item.thread.latest.preview}</span>
			{/if}
			<span class="icon-[lucide--chevron-right] size-3.5 shrink-0 text-subtle"></span>
		</button>
	{/if}
{/snippet}

{#snippet toolbar(cls: string, withTime = false)}
	{#if c.type !== 'redacted' && hovered}
		<div class="floating animate-toolbar z-10 flex items-center gap-px rounded-full p-1 {cls}" role="toolbar">
			{#if withTime}<time class="px-2 text-[11px] whitespace-nowrap text-subtle tabular-nums select-none" title={fullTime(at.ts)}>{time(at.ts)}</time>{/if}
			{#if canReact}
				{#each reactions.list as q (q)}
					<button class="grid size-8 place-items-center rounded-full text-[17px] hover:bg-hover" {@attach tip(`React ${q.startsWith('mxc://') ? '' : q}`)} aria-label={`React ${q}`} onclick={() => react(q)}>
						{#if q.startsWith('mxc://')}<MxcImage mxc={q} size={48} class="size-5 object-contain" />{:else}{q}{/if}
					</button>
				{/each}
				<button class="icon-btn size-8 rounded-full" {@attach tip('Add reaction')} aria-label="Add reaction" onclick={(e) => pickEmoji(e.currentTarget, (key) => react(key), { roomId })}><span class="icon-[lucide--smile-plus] size-[18px]"></span></button>
				<span class="mx-0.5 h-5 w-px bg-line"></span>
			{/if}
			{#if at.canReply}
				<button class="icon-btn size-8 rounded-full" {@attach tip('Reply')} aria-label="Reply" onclick={() => composer.reply(at)}><span class="icon-[lucide--reply] size-[18px]"></span></button>
			{/if}
			{#if !threadRoot && at.eventId}
				<button class="icon-btn size-8 rounded-full" {@attach tip('Thread')} aria-label="Thread" onclick={() => ui.openThread(at.eventId)}><span class="icon-[lucide--messages-square] size-[18px]"></span></button>
			{/if}
			{#if canEdit(at)}
				<button class="icon-btn size-8 rounded-full" {@attach tip('Edit')} aria-label="Edit" onclick={() => composer.edit(at)}><span class="icon-[lucide--pencil] size-[18px]"></span></button>
			{/if}
			{#if held.shift}
				<!-- Shift held: everything from the menu, laid out; Delete doesn't ask. -->
				{#each actions(true).filter((a) => !['Reply', 'Reply in thread', 'Edit'].includes(a.label)) as a (a.label)}
					{#if a.divided}<span class="mx-0.5 h-5 w-px bg-line"></span>{/if}
					<button class="icon-btn size-8 rounded-full {a.danger ? 'text-danger hover:bg-danger/12 hover:text-danger' : ''}" {@attach tip(a.label === 'Delete' ? 'Delete now' : a.label)} aria-label={a.label === 'Delete' ? 'Delete now' : a.label} onclick={() => a.run?.()}><span class="{a.icon} size-[18px]"></span></button>
				{/each}
			{:else}
				<button class="icon-btn size-8 rounded-full" {@attach tip('More')} aria-label="More" onclick={more}><span class="icon-[lucide--ellipsis] size-[18px]"></span></button>
			{/if}
		</div>
	{/if}
{/snippet}

{#if isNotice && layout.bubbles}
	<div class="my-1 flex items-center justify-center gap-1.5 px-6 text-center text-[12.5px] text-subtle" data-event-id={item.eventId}>
		{#if c.type === 'call'}<span class="icon-[lucide--phone] size-3.5 text-success"></span>{/if}
		<span>{c.type === 'notice' || c.type === 'call' ? c.text : ''}</span>
	</div>
{:else if isNotice}
	<div class="group relative flex min-h-6 items-center gap-2 py-0.5 pr-4 pl-[72px] max-sm:pl-[60px] sm:pr-14 text-sm text-muted" data-event-id={item.eventId}>
		<span class="{c.type === 'call' ? 'icon-[lucide--phone] text-success' : 'icon-[lucide--circle-dot] text-subtle/70'} absolute left-[31px] size-4 max-sm:left-[23px]"></span>
		<span class="min-w-0">{c.type === 'notice' || c.type === 'call' ? c.text : ''}</span>
		<time class="select-none shrink-0 text-[11px] text-subtle tabular-nums opacity-0 transition-opacity group-hover:opacity-100" title={fullTime(item.ts)}>{time(item.ts)}</time>
	</div>
{:else if layout.bubbles}
	{#if gap}<p class="mt-4 mb-1 text-center text-[11px] text-subtle tabular-nums select-none" title={fullTime(item.ts)}>{time(item.ts)}</p>{/if}
	<!-- svelte-ignore a11y_no_static_element_interactions -->
	<article
		class="group relative flex rounded-[22px] px-3 transition-colors sm:px-5 {sent ? 'animate-send origin-bottom-right' : arrived ? 'animate-arrive' : ''} {grouped ? 'mt-0.5' : 'mt-3'} {item.isOwn ? 'justify-end' : ''} {acting ? 'bg-accent-soft' : ''}"
		data-event-id={item.eventId}
		data-item-id={item.id}
		data-can-reply={item.canReply && c.type !== 'redacted' ? '' : undefined}
		data-can-react={canReact ? '' : undefined}
		onpointerenter={enter}
		onpointerleave={leave}
		onfocusin={enter}
		onfocusout={leave}
		ontouchstart={loadPermissions}
		oncontextmenu={more}
	>
		<div class="flex max-w-[min(78%,560px)] min-w-0 flex-col gap-1 sm:max-w-[min(560px,calc(100%-19rem))] {item.isOwn ? 'items-end' : 'ml-10 items-start'}">
			{#if !item.isOwn && !grouped}
				<button class="-mb-0.5 ml-3 truncate text-xs font-medium text-subtle hover:text-muted" style:color={color} onclick={(e) => openProfile(e, item.senderId, roomId)}>{name}{#if item.nameAmbiguous}<span class="ml-1 font-normal">{item.senderId}</span>{/if}</button>
			{/if}
			<!-- The message itself: the avatar, time and actions are placed against it. -->
			<div class="relative inline-flex max-w-full flex-col gap-1 {item.isOwn ? 'items-end self-end' : 'items-start self-start'}">
				{#if !item.isOwn && tail}
					<button class="absolute right-full bottom-0 mr-2 block rounded-full transition-opacity hover:opacity-85" aria-label="{name}’s profile" onclick={(e) => openProfile(e, item.senderId, roomId)}>
						<Avatar mxc={item.senderAvatar} {name} id={item.senderId} size={32} ring="ring-main" />
					</button>
				{/if}
				{#if item.replyTo}
					<!-- At least a readable width, even over a short bubble: it overflows the bubble's box (towards the middle) without widening it. -->
					<button class="flex w-0 min-w-[max(100%,min(260px,70vw))] items-center gap-1.5 overflow-hidden px-3 text-left text-[13px] text-muted hover:text-fg pointer-coarse:min-h-[24px]" onclick={() => jumpTo(item.replyTo!.eventId)}>
						<span class="icon-[lucide--reply] size-3 shrink-0 text-subtle"></span>
						{#if item.replyTo.state === 'ready'}
							<span class="shrink-0 font-medium text-fg/85" style:color={replyColor}>{item.replyTo.senderName ?? shortName(item.replyTo.senderId ?? '')}</span>
							{#if item.replyTo.thumb}<Thumb source={item.replyTo.thumb} size={18} />{/if}
							<span class="truncate">{item.replyTo.preview}</span>
						{:else}
							<span class="italic">{item.replyTo.state === 'pending' ? '…' : 'Unavailable'}</span>
						{/if}
					</button>
				{/if}
				{#if photos && c.type === 'media'}
					{@render grid(photos)}
					{#if c.caption}<div class="bubble relative {item.isOwn ? 'mine' : ''}"><MessageBody body={c.caption} html={c.captionHtml} edited={item.edited} /></div>{/if}
				{:else if c.type === 'media'}
					<div class="relative max-w-full">
						<!-- Pictures fill a rounded frame; a file or a recording keeps its own pill (the frame clipped its ends). -->
						<div class={c.kind === 'image' || c.kind === 'video' || c.kind === 'sticker' ? 'overflow-hidden rounded-[18px] [&>*]:mt-0! [&>*]:rounded-none' : '[&>*]:mt-0!'}>
							{#key c.media.source}
								<Media content={c} progress={item.send?.state === 'sending' ? item.send.progress : undefined} from={{ id: item.senderId, name, avatar: item.senderAvatar, ts: item.ts }} />
							{/key}
						</div>
					</div>
					{#if c.caption}<div class="bubble relative {item.isOwn ? 'mine' : ''}"><MessageBody body={c.caption} html={c.captionHtml} edited={item.edited} /></div>{/if}
				{:else if c.type === 'text' && item.jumbo}
					<div class="relative">{@render content()}</div>
				{:else}
					<div class="bubble relative {item.isOwn ? 'mine' : ''} {forYou ? 'for-you' : ''} {c.type === 'redacted' || c.type === 'utd' ? 'quiet' : ''}">{@render content()}</div>
				{/if}
				{@render toolbar(`absolute ${low ? 'top-[calc(100%-8px)]' : 'bottom-[calc(100%-8px)]'} ${item.isOwn ? 'right-1' : 'left-1'}`, true)}
			</div>
			{@render failedLine()}
			{@render reactionRow()}
			{@render threadChip()}
			{#if receipts.length}
				<span class="flex items-center gap-1.5 px-1 text-[11px] text-subtle" {@attach tip(readText)} aria-label={readText}>
					{#if item.isOwn}Seen{/if}
					<span class="flex -space-x-1">{#each receipts as r (r.userId)}<Avatar name={nameOf(r.userId)} id={r.userId} mxc={memberAvatar(r.userId)?.avatarUrl} size={14} class="ring-[1.5px] ring-main" />{/each}</span>
					{#if item.readBy.length > 5}<span>+{item.readBy.length - 5}</span>{/if}
				</span>
			{/if}
		</div>
	</article>
{:else}
	<!-- svelte-ignore a11y_no_static_element_interactions -->
	<article
		class="group relative rounded-[10px] pr-4 pl-[72px] max-sm:pl-[60px] sm:pr-14 {sent ? 'animate-send' : arrived ? 'animate-arrive' : ''} {grouped ? 'py-px' : 'mt-4 pt-0.5 pb-px'} {highlight || acting || forYou ? 'bg-accent-soft' : 'hover:bg-hover/60'}"
		data-event-id={item.eventId}
		data-item-id={item.id}
		data-can-reply={item.canReply && c.type !== 'redacted' ? '' : undefined}
		data-can-react={canReact ? '' : undefined}
		onpointerenter={enter}
		onpointerleave={leave}
		onfocusin={enter}
		onfocusout={leave}
		ontouchstart={loadPermissions}
		oncontextmenu={more}
	>
		{#if item.replyTo}
			<button
				class="relative mb-1 flex max-w-full items-center gap-1.5 text-left text-sm text-muted before:absolute before:top-1/2 before:-left-[38px] before:h-2.5 before:w-7 before:rounded-tl-md before:border-t-[1.5px] before:border-l-[1.5px] before:border-line-strong hover:text-fg"
				onclick={() => jumpTo(item.replyTo!.eventId)}
			>
				{#if item.replyTo.state === 'ready'}
					<Avatar name={item.replyTo.senderName ?? item.replyTo.senderId ?? '?'} id={item.replyTo.senderId} size={16} mxc={item.replyTo.senderId ? memberAvatar(item.replyTo.senderId)?.avatarUrl : undefined} />
					<span class="shrink-0 font-medium text-fg/85" style:color={replyColor}>{item.replyTo.senderName ?? shortName(item.replyTo.senderId ?? '')}</span>
					{#if item.replyTo.thumb}<Thumb source={item.replyTo.thumb} size={20} />{/if}
					<span class="truncate">{item.replyTo.preview}</span>
				{:else}
					<span class="italic">{item.replyTo.state === 'pending' ? '…' : 'Unavailable'}</span>
				{/if}
			</button>
		{/if}

		{#if grouped}
			<time class="select-none absolute top-[3px] left-0 w-[62px] max-sm:w-[50px] text-right text-[11px] leading-6 text-subtle tabular-nums opacity-0 transition-opacity group-hover:opacity-100" title={fullTime(item.ts)}>{time(item.ts)}</time>
		{:else}
			<button class="absolute left-4 mt-0.5 rounded-full max-sm:left-3 transition-opacity hover:opacity-85" aria-label="{name}’s profile" onclick={(e) => openProfile(e, item.senderId, roomId)}>
				<Avatar mxc={item.senderAvatar} {name} id={item.senderId} size={40} />
			</button>
			<header class="flex h-[22px] items-baseline gap-2">
				<button class="truncate text-base font-semibold hover:underline" style:color={color} onclick={(e) => openProfile(e, item.senderId, roomId)}>{name}</button>
				{#if item.nameAmbiguous}<span class="truncate text-xs text-subtle">{item.senderId}</span>{/if}
				<time class="select-none shrink-0 text-[12.5px] text-subtle tabular-nums" title={fullTime(item.ts)}>{time(item.ts)}</time>
				{#if item.shield}
					<span class="{item.shield.level === 'red' ? 'icon-[lucide--shield-alert] text-danger' : 'icon-[lucide--shield-question] text-subtle'} size-3.5 self-center" {@attach tip(item.shield?.reason ?? '')}></span>
				{/if}
			</header>
		{/if}

		{@render content()}

		{@render failedLine()}
		{@render reactionRow()}
		{@render threadChip()}

		{#if receipts.length}
			<div class="absolute right-4 bottom-1 flex -space-x-1" {@attach tip(readText)} aria-label={readText}>
				{#each receipts as r (r.userId)}
					<Avatar name={nameOf(r.userId)} id={r.userId} mxc={memberAvatar(r.userId)?.avatarUrl} size={18} class="ring-2 ring-main" />
				{/each}
				{#if item.readBy.length > 5}<span class="pl-1.5 text-[10px] text-subtle">+{item.readBy.length - 5}</span>{/if}
			</div>
		{/if}

		<!-- Above the message, so it never covers the words you're reading. -->
		{@render toolbar(`absolute right-3 ${low ? 'top-[calc(100%-6px)]' : 'bottom-[calc(100%-6px)]'}`)}
	</article>
{/if}
<style>
	:global(.flash) {
		animation: flash 1.2s ease-out;
	}
	@keyframes flash {
		0%,
		30% {
			background: var(--color-accent-soft);
		}
	}
</style>
