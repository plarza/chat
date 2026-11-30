<script lang="ts">
	// Appearance's preview: a short exchange drawn with the timeline's own bubbles and rows, so every
	// change on the page (mode, theme, layout, accent, bubble colours) shows here at once.
	import { session } from '#lib/client/state.svelte.ts';
	import { layout } from '#lib/client/prefs.svelte.ts';
	import Avatar from './Avatar.svelte';

	const me = $derived(session.value);
	const myName = $derived(me.displayName ?? 'You');
	const THEM = { name: 'Mira', id: '@mira:preview' };
	const THEIRS = 'Did you see the new proof?';
	const MINE = 'Reading it now';
</script>

{#snippet reaction()}
	<span class="mt-1.5 flex h-7 w-fit items-center gap-1.5 rounded-full border border-accent/50 bg-accent-soft pr-2.5 pl-2">
		<span class="text-base leading-none">❤️</span><span class="text-[13px] font-medium text-accent tabular-nums">1</span>
	</span>
{/snippet}

<div class="preview" aria-hidden="true">
	{#if layout.bubbles}
		<div class="flex flex-col gap-1">
			<span class="ml-[52px] text-xs font-medium text-subtle">{THEM.name}</span>
			<div class="flex items-end gap-2">
				<Avatar name={THEM.name} id={THEM.id} size={32} />
				<div class="bubble"><p class="prose-msg">{THEIRS}</p></div>
			</div>
			<div class="ml-10">{@render reaction()}</div>
			<div class="mt-2 flex justify-end"><div class="bubble mine"><p class="prose-msg">{MINE}</p></div></div>
		</div>
	{:else}
		<div class="flex flex-col gap-3.5">
			<div class="flex gap-3">
				<Avatar name={THEM.name} id={THEM.id} size={40} />
				<div class="min-w-0">
					<p class="flex h-[22px] items-baseline gap-2"><span class="font-semibold">{THEM.name}</span><span class="text-[12.5px] text-subtle tabular-nums">10:05</span></p>
					<p class="prose-msg">{THEIRS}</p>
					{@render reaction()}
				</div>
			</div>
			<div class="flex gap-3">
				<Avatar mxc={me.avatarUrl} name={myName} id={me.userId} size={40} />
				<div class="min-w-0">
					<p class="flex h-[22px] items-baseline gap-2"><span class="truncate font-semibold">{myName}</span><span class="text-[12.5px] text-subtle tabular-nums">10:06</span></p>
					<p class="prose-msg">{MINE}</p>
				</div>
			</div>
		</div>
	{/if}
</div>

<style>
	/* The page's own background, so the colours read as they will in a chat. */
	.preview {
		padding: 18px 16px;
		border-radius: 22px;
		background: var(--color-main);
		box-shadow: inset 0 0 0 1px var(--color-line);
		pointer-events: none;
		user-select: none;
	}
</style>
