<script lang="ts" generics="T extends string | number">
	/** A native select (keyboard and screen readers for free), styled like the other fields. */
	let {
		value,
		options,
		onchange,
		disabled = false,
		label,
		id,
		class: cls = 'w-36'
	}: {
		value: T;
		options: readonly { value: T; label: string; disabled?: boolean }[];
		onchange: (value: T) => void;
		disabled?: boolean;
		label?: string;
		id?: string;
		class?: string;
	} = $props();
</script>

<span class="relative inline-flex shrink-0 {cls}">
	<select
		{id}
		aria-label={label}
		class="h-9 w-full cursor-pointer appearance-none rounded-lg border border-line-strong bg-main pr-8 pl-3 text-sm text-fg transition-colors outline-none hover:border-subtle/60 focus-visible:border-accent focus-visible:ring-3 focus-visible:ring-accent/20 disabled:cursor-default disabled:opacity-60"
		{disabled}
		value={String(value)}
		onchange={(e) => {
			const raw = e.currentTarget.value;
			const opt = options.find((o) => String(o.value) === raw);
			if (opt) onchange(opt.value);
		}}
	>
		{#each options as o (o.value)}<option value={String(o.value)} disabled={o.disabled}>{o.label}</option>{/each}
	</select>
	<span class="icon-[lucide--chevron-down] pointer-events-none absolute top-1/2 right-2.5 size-4 -translate-y-1/2 text-subtle"></span>
</span>
