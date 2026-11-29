<script lang="ts" module>
	type Target = { roomId: string; threadRoot?: string; eventId: string };

	/** Which message dialog is open, if any. One at a time, mounted once in the shell. */
	export const messageDialog = $state<{ kind?: 'forward' | 'source' | 'report'; target?: Target }>({});

	export function openMessageDialog(kind: 'forward' | 'source' | 'report', target: Target) {
		messageDialog.kind = kind;
		messageDialog.target = target;
	}
</script>

<script lang="ts">
	import { segmented } from '#lib/client/motion.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { rooms } from '#lib/client/state.svelte.ts';
	import Dialog from './Dialog.svelte';
	import Switcher from './Switcher.svelte';
	import { toast } from './Toast.svelte';

	const close = () => {
		messageDialog.kind = undefined;
		messageDialog.target = undefined;
	};

	// ---- view source ----
	let source = $state<{ original?: string; latest?: string }>();
	let showLatest = $state(false);
	$effect(() => {
		source = undefined;
		showLatest = false;
		const t = $state.snapshot(messageDialog.target);
		if (messageDialog.kind === 'source' && t) {
			sdk.eventSource(t).then((s) => (source = s), (e) => ((source = {}), toast(String(e.message ?? e), 'danger')));
		}
	});
	const pretty = (json?: string) => (json ? JSON.stringify(JSON.parse(json), null, 2) : '');
	const shown = $derived(pretty(showLatest ? source?.latest : (source?.original ?? source?.latest)));
	const edited = $derived(!!source?.latest && !!source.original && source.latest !== source.original);

	// ---- report ----
	let reason = $state('');
	let reporting = $state(false);
	async function report() {
		const t = $state.snapshot(messageDialog.target);
		if (!t) return;
		reporting = true;
		try {
			await sdk.report({ roomId: t.roomId, eventId: t.eventId, reason: reason.trim() || undefined });
			toast('Reported');
			close();
		} catch (e) {
			toast((e as Error).message, 'danger');
		} finally {
			reporting = false;
			reason = '';
		}
	}

	async function forward(to: string) {
		const t = $state.snapshot(messageDialog.target);
		close();
		if (!t) return;
		try {
			await sdk.forward({ ...t, to });
			toast(`Forwarded to ${rooms.get(to)?.name ?? 'room'}`);
		} catch (e) {
			toast((e as Error).message, 'danger');
		}
	}
</script>

{#if messageDialog.kind === 'forward'}
	<Switcher onclose={close} onpick={forward} placeholder="Forward to…" only="joined" />
{:else if messageDialog.kind === 'source'}
	<Dialog title="Message source" width={680} onclose={close}>
		{#if edited}
			<div class="mb-3 flex w-fit rounded-full bg-raised p-0.5" use:segmented>
				{#each [[false, 'Original'], [true, 'Latest edit']] as const as [latest, label] (label)}
					<button class="h-8 rounded-full px-3.5 text-sm font-medium transition-colors {showLatest === latest ? 'bg-main text-fg shadow-[0_1px_2px_oklch(0_0_0/0.15)]' : 'text-muted hover:text-fg'}" aria-pressed={showLatest === latest} onclick={() => (showLatest = latest)}>{label}</button>
				{/each}
			</div>
		{/if}
		{#if !source}
			<div class="flex justify-center py-10 text-subtle"><span class="icon-[lucide--loader-circle] size-5 animate-spin"></span></div>
		{:else if shown}
			<pre class="relative overflow-x-auto rounded-lg border border-line bg-sunken p-3.5 font-mono text-[13px] leading-5 select-text">{shown}</pre>
		{:else}
			<p class="py-10 text-center text-sm text-subtle">Not available yet</p>
		{/if}
		{#snippet footer()}
			<button class="btn-soft" disabled={!shown} onclick={() => (navigator.clipboard.writeText(shown), toast('Copied'))}>Copy</button>
			<button class="btn-primary" onclick={close}>Done</button>
		{/snippet}
	</Dialog>
{:else if messageDialog.kind === 'report'}
	<Dialog title="Report message" onclose={close}>
		<label class="label mb-1.5 block" for="report-reason">Reason</label>
		<textarea id="report-reason" class="field h-24 resize-none py-2" placeholder="Optional" bind:value={reason}></textarea>
		<p class="mt-2 text-sm text-muted">Sent to your homeserver’s admins.</p>
		{#snippet footer()}
			<button class="btn-soft" onclick={close}>Cancel</button>
			<button class="btn-danger-solid" disabled={reporting} onclick={report}>Report</button>
		{/snippet}
	</Dialog>
{/if}
