<script lang="ts">
	import type { TEvent } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { composerFor } from '#lib/client/compose.svelte.ts';
	import { fullTime, stamp, time } from '#lib/client/format.ts';
	import { rooms, session, shortName, ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import Media from './Media.svelte';
	import MessageBody from './MessageBody.svelte';
	import { openMenu, type MenuItem } from './Menu.svelte';
	import { pickEmoji } from './EmojiPicker.svelte';

	let {
		item,
		grouped,
		roomId,
		threadRoot,
		highlight = false
	}: { item: TEvent; grouped: boolean; roomId: string; threadRoot?: string; highlight?: boolean } = $props();

	const c = $derived(item.content);
	const name = $derived(item.senderName ?? shortName(item.senderId));
	const isNotice = $derived(c.type === 'notice' || c.type === 'call');
	const mentionsMe = $derived(
		c.type === 'text' && !item.isOwn && (c.mentions?.includes(session.value.userId ?? '') ?? false)
	);
	const composer = $derived(composerFor(roomId, threadRoot));
	const canReact = $derived(!!item.eventId && c.type !== 'redacted' && !isNotice);
	const quick = ['👍', '❤️', '😂', '🎉'];

	function react(key: string) {
		sdk.react({ roomId, threadRoot, itemId: item.id, key }).catch((e) => console.warn(e));
	}

	function more(e: MouseEvent) {
		const items: MenuItem[] = [];
		if (item.canReply) items.push({ label: 'Reply', icon: 'icon-[lucide--reply]', action: () => composer.reply(item) });
		if (!threadRoot && item.eventId && !isNotice) items.push({ label: 'Reply in thread', icon: 'icon-[lucide--messages-square]', action: () => ui.openThread(item.eventId) });
		if (item.isOwn && item.editable && c.type === 'text') items.push({ label: 'Edit', icon: 'icon-[lucide--pencil]', action: () => composer.edit(item) });
		if (c.type === 'text') items.push({ label: 'Copy text', icon: 'icon-[lucide--copy]', action: () => navigator.clipboard.writeText(c.body) });
		if (item.eventId) items.push({ label: 'Copy link', icon: 'icon-[lucide--link]', action: async () => navigator.clipboard.writeText(await sdk.permalink({ roomId, eventId: item.eventId })) });
		if (item.send?.state === 'failed') items.push({ label: 'Retry sending', icon: 'icon-[lucide--rotate-cw]', action: () => sdk.retrySend({ roomId, threadRoot, itemId: item.id }) });
		if (c.type !== 'redacted' && (item.isOwn || canRedactOther)) {
			items.push({
				label: item.isLocal && item.send?.state !== 'sent' ? 'Cancel sending' : 'Delete',
				icon: 'icon-[lucide--trash-2]',
				danger: true,
				separator: true,
				action: () => sdk.redact({ roomId, threadRoot, itemId: item.id })
			});
		}
		openMenu(e, items);
	}

	let canRedactOther = $state(false);
	function loadPermissions() {
		if (!item.isOwn) sdk.permissions(roomId).then((p) => (canRedactOther = p.canRedactOther)).catch(() => {});
	}

	function jumpTo(eventId: string) {
		const el = document.querySelector(`[data-event-id="${CSS.escape(eventId)}"]`);
		if (el) {
			el.scrollIntoView({ block: 'center', behavior: 'smooth' });
			el.classList.add('flash');
			setTimeout(() => el.classList.remove('flash'), 1200);
		}
	}

	const receipts = $derived(item.readBy.slice(0, 5));
	const memberAvatar = (userId: string) => {
		const r = rooms.get(roomId);
		return r?.heroes.find((h) => h.userId === userId);
	};
</script>

{#if isNotice}
	<div class="group flex items-center gap-2 py-0.5 pr-4 pl-[72px] text-sm text-muted" data-event-id={item.eventId}>
		<span class="{c.type === 'call' ? 'icon-[lucide--phone] text-success' : 'icon-[lucide--arrow-right] text-subtle'} -ml-7 size-4 shrink-0"></span>
		<span class="min-w-0">{c.type === 'notice' || c.type === 'call' ? c.text : ''}</span>
		<time class="shrink-0 text-[11px] text-subtle opacity-0 group-hover:opacity-100" title={fullTime(item.ts)}>{time(item.ts)}</time>
	</div>
{:else}
	<!-- svelte-ignore a11y_no_static_element_interactions -->
	<article
		class="group relative pr-12 pl-[72px] transition-colors {grouped ? 'py-0.5' : 'mt-3 pt-1 pb-0.5'} {mentionsMe
			? 'border-l-2 border-mention bg-mention-soft'
			: highlight
				? 'bg-accent-soft'
				: 'hover:bg-hover'}"
		data-event-id={item.eventId}
		onpointerenter={loadPermissions}
		oncontextmenu={more}
	>
		{#if item.replyTo}
			<button class="relative mb-1 flex max-w-full items-center gap-1.5 text-left text-[13px] text-muted before:absolute before:top-1/2 before:-left-[38px] before:h-3 before:w-8 before:rounded-tl-md before:border-t-2 before:border-l-2 before:border-line-strong hover:text-fg" onclick={() => jumpTo(item.replyTo!.eventId)}>
				{#if item.replyTo.state === 'ready'}
					<Avatar name={item.replyTo.senderName ?? item.replyTo.senderId ?? '?'} id={item.replyTo.senderId} size={16} mxc={item.replyTo.senderId ? memberAvatar(item.replyTo.senderId)?.avatarUrl : undefined} />
					<span class="shrink-0 font-medium text-fg/90">{item.replyTo.senderName ?? shortName(item.replyTo.senderId ?? '')}</span>
					<span class="truncate">{item.replyTo.preview}</span>
				{:else}
					<span class="italic">{item.replyTo.state === 'pending' ? 'Loading…' : 'Original message unavailable'}</span>
				{/if}
			</button>
		{/if}

		{#if grouped}
			<time class="absolute top-1.5 left-0 w-[64px] pr-1 text-right text-[11px] leading-5 text-subtle opacity-0 group-hover:opacity-100" title={fullTime(item.ts)}>{time(item.ts)}</time>
		{:else}
			<div class="absolute left-4 mt-0.5">
				<Avatar mxc={item.senderAvatar} {name} id={item.senderId} size={40} />
			</div>
			<header class="flex items-baseline gap-2">
				<span class="truncate font-semibold" style="color:oklch(0.78 0.11 {[...item.senderId].reduce((h, ch) => (h * 31 + ch.charCodeAt(0)) >>> 0, 0) % 360})">{name}</span>
				{#if item.nameAmbiguous}<span class="truncate text-xs text-subtle">{item.senderId}</span>{/if}
				<time class="shrink-0 text-xs text-subtle" title={fullTime(item.ts)}>{stamp(item.ts)}</time>
				{#if item.shield}
					<span class="{item.shield.level === 'red' ? 'icon-[lucide--shield-alert] text-danger' : 'icon-[lucide--shield-question] text-subtle'} size-3.5 self-center" title={item.shield.reason}></span>
				{/if}
			</header>
		{/if}

		<div class={item.send && item.send.state !== 'sent' ? (item.send.state === 'failed' ? 'text-danger' : 'opacity-60') : ''}>
			{#if c.type === 'text'}
				<MessageBody body={c.body} html={c.html} jumbo={item.jumbo} emote={c.kind === 'emote' ? name : undefined} edited={item.edited} />
			{:else if c.type === 'media'}
				{#if c.caption}<MessageBody body={c.caption} html={c.captionHtml} edited={item.edited} />{/if}
				<Media content={c} progress={item.send?.state === 'sending' ? item.send.progress : undefined} />
			{:else if c.type === 'redacted'}
				<p class="flex items-center gap-1.5 text-sm text-subtle italic"><span class="icon-[lucide--trash-2] size-3.5"></span>Message deleted</p>
			{:else if c.type === 'utd'}
				<p class="flex items-center gap-1.5 text-sm text-subtle italic" title={c.cause}><span class="icon-[lucide--lock] size-3.5"></span>{c.cause}</p>
			{:else if c.type === 'location'}
				<a class="mt-1 flex items-center gap-2 text-sm text-accent" href={`https://www.openstreetmap.org/?mlat=${c.geoUri.slice(4).split(',')[0]}&mlon=${c.geoUri.slice(4).split(',')[1]?.split(';')[0]}`} target="_blank" rel="noreferrer">
					<span class="icon-[lucide--map-pin] size-4"></span>{c.body || 'Location'}
				</a>
			{:else if c.type === 'poll'}
				<div class="mt-1 w-full max-w-[400px] rounded-lg border border-line bg-raised p-3">
					<p class="mb-2 font-semibold">{c.question}</p>
					{#each c.answers as a (a.id)}
						{@const total = c.answers.reduce((n, x) => n + x.votes, 0)}
						<button class="relative mb-1.5 block w-full overflow-hidden rounded-md border border-line px-3 py-1.5 text-left text-sm hover:border-accent disabled:hover:border-line" disabled={c.ended} onclick={() => item.eventId && sdk.pollVote({ roomId, pollId: item.eventId, answers: [a.id] })}>
							<span class="absolute inset-y-0 left-0 bg-accent-soft" style="width:{total ? (a.votes / total) * 100 : 0}%"></span>
							<span class="relative flex justify-between"><span>{a.text}</span><span class="text-subtle tabular-nums">{a.votes}</span></span>
						</button>
					{/each}
					{#if c.ended}<p class="text-xs text-subtle">Poll ended</p>{/if}
				</div>
			{:else}
				<p class="text-sm text-subtle italic">Unsupported message</p>
			{/if}
		</div>

		{#if item.send?.state === 'failed'}
			<p class="mt-0.5 flex items-center gap-2 text-xs text-danger">
				<span class="icon-[lucide--circle-alert] size-3.5"></span>Not sent.
				<button class="font-semibold underline-offset-2 hover:underline" onclick={() => sdk.retrySend({ roomId, threadRoot, itemId: item.id })}>Retry</button>
				<button class="font-semibold underline-offset-2 hover:underline" onclick={() => sdk.redact({ roomId, threadRoot, itemId: item.id })}>Discard</button>
			</p>
		{/if}

		{#if item.reactions.length}
			<div class="mt-1 flex flex-wrap gap-1">
				{#each item.reactions as r (r.key)}
					<button
						class="flex h-6 items-center gap-1 rounded-md border px-1.5 text-sm transition-colors {r.mine ? 'border-accent bg-accent-soft' : 'border-transparent bg-raised hover:border-line-strong'}"
						title={r.senders.map(shortName).join(', ')}
						onclick={() => react(r.key)}
					>
						<span class="leading-none">{r.key.startsWith('mxc://') ? '🖼' : r.key}</span>
						<span class="text-xs font-medium tabular-nums {r.mine ? 'text-accent' : 'text-muted'}">{r.count}</span>
					</button>
				{/each}
				<button class="grid h-6 w-7 place-items-center rounded-md bg-raised text-muted opacity-0 group-hover:opacity-100 hover:text-fg" title="Add reaction" onclick={(e) => pickEmoji(e.currentTarget, react)}>
					<span class="icon-[lucide--smile-plus] size-4"></span>
				</button>
			</div>
		{/if}

		{#if item.thread && !threadRoot}
			<button class="mt-1.5 flex max-w-full items-center gap-2 rounded-md border border-line bg-raised px-2.5 py-1.5 text-left text-sm hover:border-line-strong" onclick={() => ui.openThread(item.eventId)}>
				<span class="icon-[lucide--messages-square] size-4 shrink-0 text-accent"></span>
				<span class="shrink-0 font-semibold text-accent">{item.thread.count > 0 ? `${item.thread.count} ${item.thread.count === 1 ? 'reply' : 'replies'}` : 'View thread'}</span>
				{#if item.thread.latest?.state === 'ready'}
					<span class="truncate text-muted"><span class="text-fg/80">{item.thread.latest.senderName ?? shortName(item.thread.latest.senderId ?? '')}:</span> {item.thread.latest.preview}</span>
				{/if}
			</button>
		{/if}

		{#if receipts.length}
			<div class="absolute right-3 bottom-0.5 flex -space-x-1" title="Seen by {item.readBy.map(shortName).join(', ')}">
				{#each receipts as userId (userId)}
					<Avatar name={memberAvatar(userId)?.displayName ?? userId} id={userId} mxc={memberAvatar(userId)?.avatarUrl} size={14} class="ring-2 ring-main" />
				{/each}
				{#if item.readBy.length > 5}<span class="pl-1.5 text-[10px] text-subtle">+{item.readBy.length - 5}</span>{/if}
			</div>
		{/if}

		{#if c.type !== 'redacted'}
			<div class="floating absolute -top-4 right-4 z-10 hidden items-center p-0.5 group-hover:flex" role="toolbar">
				{#if canReact}
					{#each quick as q (q)}
						<button class="grid size-8 place-items-center rounded-md text-lg hover:bg-hover" title="React {q}" onclick={() => react(q)}>{q}</button>
					{/each}
					<button class="icon-btn" title="Add reaction" onclick={(e) => pickEmoji(e.currentTarget, react)}><span class="icon-[lucide--smile-plus] size-[18px]"></span></button>
				{/if}
				{#if item.canReply}
					<button class="icon-btn" title="Reply" onclick={() => composer.reply(item)}><span class="icon-[lucide--reply] size-[18px]"></span></button>
				{/if}
				{#if !threadRoot && item.eventId}
					<button class="icon-btn" title="Reply in thread" onclick={() => ui.openThread(item.eventId)}><span class="icon-[lucide--messages-square] size-[18px]"></span></button>
				{/if}
				{#if item.isOwn && item.editable && c.type === 'text'}
					<button class="icon-btn" title="Edit" onclick={() => composer.edit(item)}><span class="icon-[lucide--pencil] size-[18px]"></span></button>
				{/if}
				<button class="icon-btn" title="More" onclick={more}><span class="icon-[lucide--ellipsis] size-[18px]"></span></button>
			</div>
		{/if}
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
