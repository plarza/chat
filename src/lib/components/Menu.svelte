<script lang="ts" module>
	export interface MenuItem {
		label: string;
		icon?: string;
		danger?: boolean;
		checked?: boolean;
		disabled?: boolean;
		action?: () => void;
		/** A divider before this item. */
		separator?: boolean;
	}

	export interface MenuOptions {
		/** A row of reactions above the items (a message's menu). */
		reactions?: { quick: string[]; mine: string[]; react: (key: string) => void; more: () => void };
		/** From a button: line up with its right edge rather than its left (a button at the end of a row). */
		alignEnd?: boolean;
	}

	interface Open extends MenuOptions {
		items: MenuItem[];
		x: number;
		y: number;
	}

	export const menu = $state<{ open?: Open }>({});

	/** Open a menu at the pointer (context menu) or below an element (button). */
	export function openMenu(e: MouseEvent, items: MenuItem[], opts: MenuOptions = {}) {
		e.preventDefault();
		e.stopPropagation();
		let x = e.clientX;
		let y = e.clientY;
		if (e.type === 'click' && e.currentTarget instanceof HTMLElement) {
			const r = e.currentTarget.getBoundingClientRect();
			x = opts.alignEnd ? r.right : r.left;
			y = r.bottom + 4;
		}
		menu.open = { items, x, y, ...opts };
	}
</script>

<script lang="ts">
	import { haptic, touch } from '#lib/client/device.ts';
	import { vanish } from '#lib/client/motion.ts';
	import MxcImage from './MxcImage.svelte';

	let el = $state<HTMLDivElement>();
	let pos = $state({ x: 0, y: 0 });
	let focused = $state(-1);
	// It grows from where it was opened: the pointer, or the button's corner.
	const origin = $derived(menu.open ? `${Math.round(menu.open.x - pos.x)}px ${Math.round(menu.open.y - pos.y)}px` : 'top left');

	$effect(() => {
		const o = menu.open;
		if (!o || !el || touch) return;
		// Keep the menu inside the viewport.
		const r = el.getBoundingClientRect();
		const left = o.alignEnd ? o.x - r.width : o.x;
		pos = {
			x: Math.max(8, Math.min(left, innerWidth - r.width - 8)),
			y: o.y + r.height > innerHeight - 8 ? Math.max(8, o.y - r.height) : o.y
		};
		focused = -1;
		el.focus();
	});

	/** The sheet slides back down before it goes. */
	let dismissing = $state<Open>();
	const closing = $derived(!!menu.open && dismissing === menu.open);
	$effect(() => {
		void menu.open;
		dragFrom = undefined;
		dragY = 0;
	});
	function close() {
		if (!touch || !menu.open) return void (menu.open = undefined);
		if (closing) return;
		const sheet = menu.open;
		dismissing = sheet;
		setTimeout(() => {
			if (menu.open === sheet) menu.open = undefined;
			if (dismissing === sheet) dismissing = undefined;
		}, 240);
	}

	// Drag the sheet down to dismiss it.
	let dragY = $state(0);
	let dragFrom = $state<number>();
	function cancelDrag() {
		dragFrom = undefined;
		dragY = 0;
	}
	function dragStart(e: TouchEvent) {
		if (e.touches.length !== 1) return cancelDrag();
		const list = (e.currentTarget as HTMLElement).querySelector('[data-sheet-list]');
		if (list && list.scrollTop > 0 && list.contains(e.target as Node)) return;
		dragFrom = e.touches[0].clientY;
	}
	function dragMove(e: TouchEvent) {
		if (dragFrom === undefined) return;
		dragY = Math.max(0, e.touches[0].clientY - dragFrom);
	}
	function dragEnd() {
		if (dragFrom === undefined) return;
		dragFrom = undefined;
		if (dragY > 90) close();
		else dragY = 0;
	}

	function run(item: MenuItem) {
		if (item.disabled) return;
		menu.open = undefined;
		dismissing = undefined;
		dragY = 0;
		item.action?.();
	}

	/** A reaction from the menu's row: `r` is read now, since running it closes the menu `r` came from. */
	function react(r: NonNullable<MenuOptions['reactions']>, key: string) {
		const add = r.react;
		run({ label: key, action: () => add(key) });
	}

	function onkeydown(e: KeyboardEvent) {
		if (e.metaKey || e.ctrlKey || e.altKey) return;
		const items = menu.open?.items ?? [];
		if (e.key === 'Escape') close();
		else if (e.key === 'ArrowDown') {
			e.preventDefault();
			focused = (focused + 1) % items.length;
		} else if (e.key === 'ArrowUp') {
			e.preventDefault();
			focused = (focused - 1 + items.length) % items.length;
		} else if (e.key === 'Enter' && items[focused]) run(items[focused]);
	}
</script>

<svelte:window onblur={() => !touch && close()} onresize={() => !touch && close()} onkeydown={(e) => touch && menu.open && e.key === 'Escape' && close()} />

<!-- A reaction: an emoji, or a custom one's image. -->
{#snippet glyph(key: string, size: string)}
	{#if key.startsWith('mxc://')}<MxcImage mxc={key} size={64} class="{size} object-contain" />{:else}{key}{/if}
{/snippet}

{#if menu.open && touch}
	{const o = $derived(menu.open)}
	<!-- svelte-ignore a11y_no_static_element_interactions, a11y_click_events_have_key_events -->
	<div class="animate-backdrop fixed inset-0 z-50 bg-black/40 transition-opacity duration-200 {closing ? 'opacity-0' : ''}" onclick={close}></div>
	<div
		class="animate-sheet fixed inset-x-0 bottom-0 z-50 flex max-h-[85dvh] flex-col px-2 pb-[max(8px,env(safe-area-inset-bottom))] {dragFrom === undefined ? 'transition-transform duration-[240ms] ease-[cubic-bezier(0.32,0.72,0,1)]' : ''}"
		style="transform:translateY({closing ? '110%' : `${dragY}px`})"
		role="menu"
		tabindex="-1"
		ontouchstart={dragStart}
		ontouchmove={dragMove}
		ontouchend={dragEnd}
		ontouchcancel={cancelDrag}
	>
		{#if o.reactions}
			{const r = $derived(o.reactions)}
			<div class="mb-2 flex items-center justify-between rounded-[22px] bg-float px-2 py-1.5 shadow-[0_8px_24px_oklch(0_0_0/0.2)]">
				{#each r.quick as q (q)}
					<button
						class="grid size-11 place-items-center rounded-full text-[26px] leading-none transition-transform active:scale-125 {r.mine.includes(q) ? 'bg-accent-soft' : ''}"
						aria-label={`React ${q}`}
						onclick={() => (haptic(), react(r, q))}>{@render glyph(q, 'size-8')}</button
					>
				{/each}
				<button class="grid size-11 place-items-center rounded-full bg-hover text-muted" aria-label="More reactions" onclick={() => run({ label: 'more', action: r.more })}>
					<span class="icon-[lucide--smile-plus] size-[22px]"></span>
				</button>
			</div>
		{/if}
		<div data-sheet-list class="scroll min-h-0 overflow-hidden rounded-[18px] bg-float shadow-[0_8px_24px_oklch(0_0_0/0.2)]">
			{#each o.items as item, i (i)}
				{#if item.separator && i > 0}<div class="h-2 bg-sunken/80"></div>{:else if i > 0}<div class="ml-[52px] h-px bg-line"></div>{/if}
				<button
					role="menuitem"
					class="flex h-[52px] w-full items-center gap-4 px-4 text-left text-[17px] active:bg-active disabled:opacity-40 {item.danger ? 'text-danger' : 'text-fg'}"
					disabled={item.disabled}
					onclick={() => run(item)}
				>
					{#if item.icon}<span class="{item.icon} size-[21px] shrink-0 {item.danger ? '' : 'text-muted'}"></span>{/if}
					<span class="flex-1 truncate">{item.label}</span>
					{#if item.checked}<span class="icon-[lucide--check] size-5 text-fg"></span>{/if}
				</button>
			{/each}
		</div>
		<button class="mt-2 h-[52px] w-full shrink-0 rounded-[18px] bg-float text-[17px] font-semibold text-fg shadow-[0_8px_24px_oklch(0_0_0/0.2)] active:bg-active" onclick={close}>Cancel</button>
	</div>
{:else if menu.open}
	<!-- svelte-ignore a11y_no_static_element_interactions -->
	<div class="fixed inset-0 z-50" onpointerdown={close} oncontextmenu={(e) => (e.preventDefault(), close())}></div>
	<div
		bind:this={el}
		class="floating animate-menu fixed z-50 min-w-60 rounded-[22px] p-1.5 outline-none"
		style="left:{pos.x}px;top:{pos.y}px;transform-origin:{origin}"
		out:vanish
		role="menu"
		tabindex="-1"
		{onkeydown}
	>
		{#if menu.open.reactions}
			{const r = $derived(menu.open.reactions)}
			<div class="flex items-center justify-between px-0.5 pt-0.5 pb-1">
				{#each r.quick as q (q)}
					<button class="grid size-9 place-items-center rounded-full text-[19px] leading-none transition-[background-color,transform] duration-75 hover:bg-hover active:scale-110 {r.mine.includes(q) ? 'bg-accent-soft hover:bg-accent-soft' : ''}" aria-label={`React ${q}`} onclick={() => react(r, q)}>
						{@render glyph(q, 'size-[22px]')}
					</button>
				{/each}
				<button class="grid size-9 place-items-center rounded-full text-muted transition-colors duration-75 hover:bg-hover hover:text-fg" aria-label="More reactions" onclick={() => run({ label: 'more', action: r.more })}>
					<span class="icon-[lucide--smile-plus] size-[19px]"></span>
				</button>
			</div>
			<div class="mx-2.5 mb-1 h-px bg-line"></div>
		{/if}
		{#each menu.open.items as item, i (i)}
			{#if item.separator}<div class="mx-2.5 my-1 h-px bg-line"></div>{/if}
			<button
				role="menuitem"
				class="flex h-10 w-full items-center gap-3 rounded-[16px] px-3 text-left text-[14.5px] transition-colors duration-75 disabled:opacity-40 {item.danger ? 'text-danger' : 'text-fg'} {focused === i
					? item.danger
						? 'bg-danger/10'
						: 'bg-hover'
					: ''}"
				disabled={item.disabled}
				onclick={() => run(item)}
				onpointerenter={() => (focused = i)}
				onpointerleave={() => (focused = -1)}
			>
				{#if item.icon}<span class="{item.icon} size-[17px] shrink-0 {item.danger ? '' : 'text-muted'}"></span>{/if}
				<span class="flex-1 truncate">{item.label}</span>
				{#if item.checked}<span class="icon-[lucide--check] size-4 text-fg"></span>{/if}
			</button>
		{/each}
	</div>
{/if}
