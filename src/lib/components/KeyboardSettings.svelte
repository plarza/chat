<script lang="ts">
	import { FIXED, SHORTCUTS, chordOf, isChord, keycaps, shortcuts, type ShortcutId } from '#lib/client/shortcuts.svelte.ts';
	import { toast } from './Toast.svelte';

	const groups = ['Moving around', 'In a chat', 'A selected message', 'Photos'] as const;
	const ids = Object.keys(SHORTCUTS) as ShortcutId[];

	/** The shortcut waiting for its new keys. */
	let recording = $state<ShortcutId>();

	function record(e: KeyboardEvent) {
		if (!recording || !isChord(e)) return;
		e.preventDefault();
		e.stopPropagation();
		const id = recording;
		// Escape gives up; Backspace or Delete turns the shortcut off.
		if (e.key === 'Escape' && !e.metaKey && !e.ctrlKey && !e.altKey && !e.shiftKey) return void (recording = undefined);
		if ((e.key === 'Backspace' || e.key === 'Delete') && !e.metaKey && !e.ctrlKey && !e.altKey) {
			shortcuts.set(id, '');
			recording = undefined;
			return;
		}
		const chord = chordOf(e);
		const clash = shortcuts.clash(id, chord);
		if (clash) return toast(`${keycaps(chord).join(' ')} is already “${SHORTCUTS[clash].label}”`, 'danger');
		shortcuts.set(id, chord);
		recording = undefined;
	}
</script>

<svelte:window onkeydowncapture={record} />

{#snippet caps(chord: string)}
	{#if chord}
		<span class="flex items-center gap-1">
			{#each keycaps(chord) as k, i (i)}<kbd class="key">{k}</kbd>{/each}
		</span>
	{:else}
		<span class="text-sm text-subtle">Off</span>
	{/if}
{/snippet}

<h2 class="text-lg font-semibold tracking-tight">Keyboard</h2>
<p class="mt-1 text-sm text-muted">Click a shortcut, then press the keys you want. Backspace turns it off.</p>

{#each groups as g (g)}
	{@const custom = ids.filter((id) => SHORTCUTS[id].group === g)}
	{@const fixed = FIXED.filter((f) => f.group === g)}
	<p class="label mt-6 mb-2 px-1">{g}</p>
	<div class="settings-group">
		{#each custom as id (id)}
			{@const changed = id in shortcuts.custom}
			<div class="setting">
				<span class="min-w-0">{SHORTCUTS[id].label}</span>
				<span class="flex items-center gap-1">
					{#if changed && recording !== id}
						<button class="icon-btn size-7" aria-label="Reset {SHORTCUTS[id].label}" title="Back to {keycaps(SHORTCUTS[id].keys).join(' ')}" onclick={() => shortcuts.reset(id)}>
							<span class="icon-[lucide--rotate-ccw] size-3.5"></span>
						</button>
					{/if}
					<button
						class="flex h-8 min-w-20 items-center justify-center rounded-lg px-2 transition-colors {recording === id ? 'bg-accent-soft ring-2 ring-accent' : 'hover:bg-hover'}"
						aria-label="Change {SHORTCUTS[id].label}"
						onclick={() => (recording = recording === id ? undefined : id)}
						onblur={() => recording === id && (recording = undefined)}
					>
						{#if recording === id}<span class="text-sm text-accent">Press keys…</span>{:else}{@render caps(shortcuts.keys(id))}{/if}
					</button>
				</span>
			</div>
		{/each}
		{#each fixed as f (f.label)}
			<div class="setting">
				<span class="min-w-0">{f.label}</span>
				<span class="flex items-center gap-1.5 px-2 text-muted">
					{#each f.keys as k, i (k)}
						{#if i}<span class="text-xs text-subtle">or</span>{/if}
						{@render caps(k)}
					{/each}
				</span>
			</div>
		{/each}
	</div>
{/each}

{#if Object.keys(shortcuts.custom).length}
	<button class="btn-soft mt-6" onclick={() => shortcuts.reset()}>Reset all shortcuts</button>
{/if}

<style>
	.key {
		display: inline-grid;
		place-items: center;
		min-width: 24px;
		height: 24px;
		padding: 0 6px;
		border-radius: 6px;
		font: 500 12px/1 var(--font-sans, inherit);
		color: var(--color-fg);
		background: var(--color-raised);
		box-shadow: inset 0 -1px 0 var(--color-line-strong);
	}
</style>
