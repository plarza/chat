<script lang="ts">
	import { linkify, sanitize, stripReplyFallback } from '#lib/client/format.ts';
	import { avatarUrl } from '#lib/client/media.ts';
	import { rooms, session, ui } from '#lib/client/state.svelte.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { profileCard } from './ProfileCard.svelte';

	let { body, html, jumbo = false, emote, edited = false }: { body: string; html?: string; jumbo?: boolean; emote?: string; edited?: boolean } = $props();

	const rendered = $derived(html ? sanitize(html) : linkify(stripReplyFallback(body)));

	// Wire up what sanitized HTML can't do on its own: pills, spoilers, inline mxc images.
	function enhance(el: HTMLElement) {
		const run = () => {
			const me = session.value.userId;
			for (const a of el.querySelectorAll<HTMLElement>('a.pill[data-user]')) {
				if (a.dataset.user === me) a.classList.add('me');
				if (!a.textContent?.startsWith('@')) a.textContent = `@${a.textContent}`;
			}
			for (const img of el.querySelectorAll<HTMLImageElement>('img[data-mxc]')) {
				const size = img.hasAttribute('data-mx-emoticon') ? 32 : Math.min(Number(img.getAttribute('height')) || 128, 256);
				avatarUrl(img.dataset.mxc!, size).then((u) => (img.src = u)).catch(() => {});
			}
		};
		run();
		$effect(() => {
			void rendered;
			run();
		});
	}

	async function onclick(e: MouseEvent) {
		const t = e.target as HTMLElement;
		const spoiler = t.closest<HTMLElement>('[data-mx-spoiler]');
		if (spoiler) return spoiler.classList.toggle('shown');
		const user = t.closest<HTMLElement>('a[data-user]');
		if (user) {
			e.preventDefault();
			profileCard.open = { userId: user.dataset.user!, roomId: ui.roomId, anchor: user.getBoundingClientRect() };
			return;
		}
		const room = t.closest<HTMLElement>('a[data-room]');
		if (room) {
			e.preventDefault();
			const target = room.dataset.room!;
			try {
				const known = target.startsWith('!') ? rooms.get(target) : rooms.all.find((r) => r.alias === target);
				const id = known?.id ?? (await sdk.joinRoom({ idOrAlias: target }));
				if (room.dataset.event) ui.jump(id, room.dataset.event);
				else ui.reveal(id);
			} catch {}
		}
	}
</script>

<!-- svelte-ignore a11y_click_events_have_key_events, a11y_no_static_element_interactions -->
<div
	class="prose-msg {html ? 'html' : ''} {jumbo ? 'text-[2.6rem] leading-tight' : ''} {emote ? 'italic' : ''}"
	use:enhance
	{onclick}
>
	{#if emote}<span class="not-italic">* {emote} </span>{/if}{@html rendered}{#if edited}<span class="ml-1 text-[11px] text-subtle select-none">(edited)</span>{/if}
</div>
