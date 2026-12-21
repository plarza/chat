<script lang="ts">
	import { fromAction } from 'svelte/attachments';
	// Your settings, in the left sidebar in place of the chats (from your avatar). The sidebar's
	// search finds settings here: as you type, every match across the pages, best first, each with
	// where it is and what it's set to; a switch or a choice can be changed right in the list, and
	// anything else opens its page with the setting brought into view and pointed out.
	import { ui, type AccountSettingsTab } from '#lib/client/state.svelte.ts';
	import { marked, PAGES, searchSettings, spotlight, type Hit, type SettingEntry } from '#lib/client/settings-search.ts';
	import { segmented } from '#lib/client/motion.ts';
	import AccountPages from './AccountPages.svelte';
	import Empty from './Empty.svelte';
	import Toggle from './Toggle.svelte';
	import { tick } from 'svelte';

	let { query = '', onpick }: { query?: string; onpick?: () => void } = $props();

	const tab = $derived<AccountSettingsTab>(ui.account ?? 'home');
	const hits = $derived(searchSettings(query));
	let active = $state(0);
	$effect(() => {
		void query;
		active = 0;
	});

	let pageEl = $state<HTMLElement>();
	let listEl = $state<HTMLElement>();

	/** A result picked: done, or its page opened on it. */
	export function pick(entry: SettingEntry) {
		onpick?.();
		if (entry.run) return entry.run();
		ui.showSetting(entry.page, entry.id.startsWith('page-') ? undefined : entry.id);
		pending = entry;
	}
	let pending: SettingEntry | undefined;

	// Once the page shows, the setting on it.
	$effect(() => {
		const s = ui.spotlight;
		void ui.account;
		if (!s || !pending || pending.id !== s.id) return;
		const entry = pending;
		pending = undefined;
		let stop: (() => void) | undefined;
		tick().then(() => pageEl && (stop = spotlight(pageEl, entry)));
		return () => stop?.();
	});

	/** Arrows move through the results, Enter picks one: from the search field. */
	export function key(e: KeyboardEvent) {
		if (!query || !hits.length) return false;
		if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
			active = (active + (e.key === 'ArrowDown' ? 1 : -1) + hits.length) % hits.length;
			void tick().then(() => listEl?.querySelector('[data-active]')?.scrollIntoView({ block: 'nearest' }));
			return true;
		}
		if (e.key === 'Enter') {
			pick(hits[active].entry);
			return true;
		}
		return false;
	}

	const where = (e: SettingEntry) => [e.page === 'home' ? undefined : PAGES[e.page].label, e.section].filter((x) => x && x !== e.label).join(' · ');
	const iconOf = (e: SettingEntry) => e.icon ?? (e.page === 'home' ? 'icon-[lucide--settings]' : PAGES[e.page].icon);
</script>

{#snippet result(h: Hit, i: number)}
	{const e = $derived(h.entry)}
	{const detail = $derived(e.value?.())}
	<!-- The row opens it; a switch or choice in it changes it where it is. -->
	<div class="hit {e.danger ? 'danger' : ''}" role="option" aria-selected={i === active} data-active={i === active ? '' : undefined} tabindex="-1" onpointermove={() => (active = i)}>
		<button class="open" onclick={() => pick(e)} aria-label={`${e.label}${where(e) ? `, in ${where(e)}` : ''}`}></button>
		<span class="icon"><span class="{iconOf(e)} size-[17px]"></span></span>
		<span class="min-w-0 flex-1">
			<span class="block truncate text-[15px] leading-5 font-medium">
				{#each marked(e.label, h.marks) as part, j (j)}{#if part.mark}<mark>{part.text}</mark>{:else}{part.text}{/if}{/each}
			</span>
			{#if where(e)}<span class="block truncate text-[12.5px] leading-4 text-subtle">{where(e)}</span>{/if}
		</span>
		{#if e.toggle}
			<span class="control"><Toggle checked={e.toggle.get()} onchange={e.toggle.set} label={e.label} /></span>
		{:else if e.choices}
			<span class="control flex shrink-0 rounded-full bg-raised p-0.5" {@attach fromAction(segmented)}>
				{#each e.choices.options as [id, text] (id)}
					{const on = $derived(e.choices.get() === id)}
					<button class="h-7 rounded-full px-2.5 text-[12.5px] font-medium transition-colors {on ? 'bg-main text-fg shadow-[0_1px_2px_oklch(0_0_0/0.15)]' : 'text-muted hover:text-fg'}" aria-pressed={on} onclick={() => e.choices!.set(id)}>{text}</button>
				{/each}
			</span>
		{:else}
			{#if detail}<span class="shrink-0 text-[13px] {e.warn?.() ? 'text-warning' : 'text-subtle'}">{detail}</span>{/if}
			{#if !e.run}<span class="icon-[lucide--chevron-right] size-4 shrink-0 text-subtle"></span>{/if}
		{/if}
	</div>
{/snippet}

{#if query.trim()}
	<div class="scroll min-h-0 flex-1 px-[12px] pt-1 pb-8" bind:this={listEl}>
		{#if hits.length}
			<div class="animate-fade space-y-0.5" role="listbox" aria-label="Settings found">
				{#each hits as h, i (h.entry.id)}
					{@render result(h, i)}
				{/each}
			</div>
		{:else}
			<Empty icon="icon-[lucide--search-x]" title="No results" />
		{/if}
	</div>
{:else}
	<div class="page animate-fade flex min-h-0 flex-1 flex-col" bind:this={pageEl}>
		<AccountPages {tab} go={(t) => (ui.account = t)} />
	</div>
{/if}

<style>
	/* In line with the search above. */
	.page :global(.settings-pane) {
		padding-inline: 12px;
	}
	.hit {
		position: relative;
		display: flex;
		align-items: center;
		gap: 12px;
		min-height: 56px;
		padding: 8px 14px 8px 10px;
		border-radius: 18px;
		outline: none;
	}
	.hit[data-active] {
		background: var(--color-hover);
	}
	/* The whole row opens it, under the controls in it. */
	.open {
		position: absolute;
		inset: 0;
		border-radius: inherit;
	}
	.open:focus-visible {
		box-shadow: inset 0 0 0 2px var(--color-accent);
	}
	.icon {
		position: relative;
		display: grid;
		width: 34px;
		height: 34px;
		flex-shrink: 0;
		place-items: center;
		border-radius: 11px;
		background: var(--color-sunken);
		color: var(--color-muted);
		pointer-events: none;
	}
	.hit > span:not(.control) {
		pointer-events: none;
	}
	.control {
		position: relative;
	}
	.danger,
	.danger .icon {
		color: var(--color-danger);
	}
	mark {
		background: none;
		color: inherit;
		font-weight: 700;
		text-decoration: underline;
		text-decoration-color: color-mix(in oklab, var(--color-accent) 70%, transparent);
		text-decoration-thickness: 2px;
		text-underline-offset: 3px;
	}
</style>
