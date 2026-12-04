<script lang="ts" module>
	/** Moves a room into one of your spaces, out of the ones it was in. */
	export const moving = $state<{ roomId?: string }>({});
</script>

<script lang="ts">
	import { sdk } from '#lib/client/bridge.ts';
	import { rooms } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import Dialog from './Dialog.svelte';
	import { toast } from './Toast.svelte';

	let { editable }: { editable: Set<string> } = $props();

	const close = () => (moving.roomId = undefined);
	const room = $derived(moving.roomId ? rooms.get(moving.roomId) : undefined);
	const spaces = $derived(rooms.spaces.filter((s) => editable.has(s.id)));
	/** The space it sits in directly: the deepest one holding it. */
	const parent = $derived(room && rooms.spaces.filter((s) => s.descendants.includes(room.id)).sort((a, b) => b.level - a.level)[0]?.id);
	let busy = $state<string>();

	async function move(spaceId: string, name: string) {
		const roomId = moving.roomId;
		if (!roomId) return;
		busy = spaceId;
		try {
			await sdk.addToSpace({ roomId, spaceId, move: true });
			toast(`Moved to ${name}`);
			close();
		} catch (e) {
			toast((e as Error).message, 'danger');
		} finally {
			busy = undefined;
		}
	}
</script>

{#if room}
	<Dialog title="Move to space" onclose={close}>
		<ul class="space-y-0.5">
			{#each spaces as s (s.id)}
				{@const here = s.id === parent}
				<li>
					<button class="row h-14 w-full gap-3 rounded-full pr-4 pl-2" disabled={!!busy} aria-pressed={here} onclick={() => (here ? close() : move(s.id, s.name))}>
						<Avatar mxc={s.avatarUrl} name={s.name} id={s.id} size={40} shape="squircle" />
						<span class="min-w-0 flex-1 truncate text-left font-medium">{s.name}</span>
						{#if busy === s.id}
							<span class="icon-[lucide--loader-circle] size-[18px] shrink-0 animate-spin text-subtle"></span>
						{:else if here}
							<span class="icon-[lucide--check] size-[18px] shrink-0 text-accent"></span>
						{/if}
					</button>
				</li>
			{:else}
				<li class="py-12 text-center text-sm text-subtle">No spaces</li>
			{/each}
		</ul>
	</Dialog>
{/if}
