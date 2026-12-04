<script lang="ts">
	let { checked, onchange, label, disabled = false }: { checked: boolean; onchange: (on: boolean) => void; label: string; disabled?: boolean } = $props();
</script>

<!-- Locked, only the track fades: the knob stays white in both themes, as the system's does. -->
<span class="relative inline-flex shrink-0">
	<input type="checkbox" role="switch" class="peer absolute inset-0 cursor-pointer opacity-0 disabled:cursor-default" aria-label={label} {checked} {disabled} onchange={(e) => onchange(e.currentTarget.checked)} />
	<span class="switch pointer-events-none relative h-6 w-10 rounded-full bg-line-strong transition-colors peer-checked:bg-accent peer-focus-visible:ring-2 peer-focus-visible:ring-accent/50 peer-disabled:bg-line-strong/50 peer-checked:peer-disabled:bg-accent/50 after:absolute after:top-0.5 after:left-0.5 after:size-5 after:rounded-full after:bg-white after:shadow-sm after:transition-transform peer-checked:after:translate-x-4"></span>
</span>
