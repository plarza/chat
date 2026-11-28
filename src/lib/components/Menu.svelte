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

	interface Open {
		items: MenuItem[];
		x: number;
		y: number;
	}

	export const menu = $state<{ open?: Open }>({});

	/** Open a menu at the pointer (context menu) or below an element (button). */
	export function openMenu(e: MouseEvent, items: MenuItem[]) {
		e.preventDefault();
		e.stopPropagation();
		let x = e.clientX;
		let y = e.clientY;
		if (e.type === 'click' && e.currentTarget instanceof HTMLElement) {
			const r = e.currentTarget.getBoundingClientRect();
			x = r.left;
			y = r.bottom + 4;
		}
		menu.open = { items, x, y };
	}
</script>

<script lang="ts">
	let el = $state<HTMLDivElement>();
	let pos = $state({ x: 0, y: 0 });
	let focused = $state(-1);

	$effect(() => {
		const o = menu.open;
		if (!o || !el) return;
		// Keep the menu inside the viewport.
		const r = el.getBoundingClientRect();
		pos = {
			x: Math.max(8, Math.min(o.x, innerWidth - r.width - 8)),
			y: o.y + r.height > innerHeight - 8 ? Math.max(8, o.y - r.height) : o.y
		};
		focused = -1;
		el.focus();
	});

	function close() {
		menu.open = undefined;
	}

	function run(item: MenuItem) {
		if (item.disabled) return;
		close();
		item.action?.();
	}

	function onkeydown(e: KeyboardEvent) {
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

<svelte:window onblur={close} onresize={close} />

{#if menu.open}
	<!-- svelte-ignore a11y_no_static_element_interactions -->
	<div class="fixed inset-0 z-50" onpointerdown={close} oncontextmenu={(e) => (e.preventDefault(), close())}></div>
	<div
		bind:this={el}
		class="floating animate-pop fixed z-50 min-w-52 p-1 outline-none"
		style="left:{pos.x}px;top:{pos.y}px"
		role="menu"
		tabindex="-1"
		{onkeydown}
	>
		{#each menu.open.items as item, i (i)}
			{#if item.separator}<div class="mx-2 my-1 h-px bg-line"></div>{/if}
			<button
				role="menuitem"
				class="flex h-8 w-full items-center gap-2.5 rounded-md px-2 text-left text-[13px] transition-colors duration-75 disabled:opacity-40 {item.danger ? 'text-danger' : 'text-fg'} {focused === i
					? item.danger
						? 'bg-danger/10'
						: 'bg-hover'
					: ''}"
				disabled={item.disabled}
				onclick={() => run(item)}
				onpointerenter={() => (focused = i)}
				onpointerleave={() => (focused = -1)}
			>
				{#if item.icon}<span class="{item.icon} size-4 shrink-0 {item.danger ? '' : 'text-muted'}"></span>{/if}
				<span class="flex-1 truncate">{item.label}</span>
				{#if item.checked}<span class="icon-[lucide--check] size-4 text-accent"></span>{/if}
			</button>
		{/each}
	</div>
{/if}
