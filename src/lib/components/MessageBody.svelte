<script module lang="ts">
	import { linkify, sanitize, stripReplyFallback } from '#lib/client/format.ts';

	// Sanitizing is the costly part of showing a message, and the same bodies are shown again
	// and again (switching rooms, scrolling back, a thread beside its room): keep the results.
	const memo = new Map<string, string>();
	function render(body: string, html?: string): string {
		const key = html === undefined ? `t${body}` : `h${html}`;
		let out = memo.get(key);
		if (out === undefined) {
			out = html === undefined ? linkify(stripReplyFallback(body)) : sanitize(html);
			if (memo.size >= 3000) memo.delete(memo.keys().next().value!);
		} else memo.delete(key);
		memo.set(key, out);
		return out;
	}
</script>

<script lang="ts">
	import { fromAction } from 'svelte/attachments';
	import { avatarUrl } from '#lib/client/media.ts';
	import { rooms, session, ui } from '#lib/client/state.svelte.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { profileCard } from './ProfileCard.svelte';

	let { body, html, jumbo = false, emote, edited = false }: { body: string; html?: string; jumbo?: boolean; emote?: string; edited?: boolean } = $props();

	const rendered = $derived(render(body, html || undefined));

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
		$effect(() => {
			if (rendered.includes('data-user') || rendered.includes('data-mxc')) run();
		});
	}

	async function onclick(e: MouseEvent) {
		const t = e.target as HTMLElement;
		const spoiler = t.closest<HTMLElement>('[data-mx-spoiler]');
		if (spoiler) {
			spoiler.classList.toggle('shown');
			return;
		}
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
	{@attach fromAction(enhance)}
	{onclick}
>
	{#if emote}<span class="not-italic">* {emote} </span>{/if}{@html rendered}{#if edited}<span class="edited ml-1 text-[11px] select-none">(edited)</span>{/if}
</div>
