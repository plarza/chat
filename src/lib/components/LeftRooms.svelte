<script lang="ts" module>
	export const leftRooms = $state({ open: false });
</script>

<script lang="ts">
	import Empty from './Empty.svelte';
	import { sdk } from '#lib/client/bridge.ts';
	import { ui } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import Dialog from './Dialog.svelte';
	import { toast } from './Toast.svelte';
	import { forgetRoom } from '#lib/client/actions.ts';

	type Left = Awaited<ReturnType<typeof sdk.leftRooms>>[number];
	let list = $state.raw<Left[]>();
	let busy = $state<string>();
	const close = () => (leftRooms.open = false);

	const load = () => sdk.leftRooms().then((l) => (list = l.sort((a, b) => a.name.localeCompare(b.name))), (e) => ((list = []), toast(e.message, 'danger')));
	$effect(() => void load());

	async function act(r: Left, what: 'rejoin' | 'forget') {
		busy = r.id;
		try {
			if (what === 'rejoin') {
				const id = await sdk.joinRoom({ idOrAlias: r.id });
				if (r.isSpace) ui.go(id);
				else ui.reveal(id);
				close();
			} else {
				if (!(await forgetRoom(r.name))) return;
				await sdk.forgetRoom(r.id);
				await load();
			}
		} catch (e) {
			toast((e as Error).message, 'danger');
		} finally {
			busy = undefined;
		}
	}
</script>

<Dialog title="Left rooms" onclose={close} width={520}>
	<ul class="min-h-48">
		{#if !list}
			<li class="flex justify-center py-16 text-subtle"><span class="icon-[lucide--loader-circle] size-5 animate-spin"></span></li>
		{:else}
			{#each list as r (r.id)}
				<li class="flex items-center gap-3 rounded-[20px] px-2.5 py-2 transition-colors duration-75 hover:bg-hover">
					<Avatar mxc={r.avatarUrl} name={r.name} id={r.id} size={36} shape={r.isSpace ? 'squircle' : 'circle'} />
					<span class="min-w-0 flex-1">
						<span class="block truncate font-medium">{r.name}</span>
						{#if r.banned}<span class="block text-sm text-danger">Banned</span>{/if}
					</span>
					{#if !r.banned}<button class="btn-soft shrink-0" disabled={busy === r.id} onclick={() => act(r, 'rejoin')}>Rejoin</button>{/if}
					<button class="btn-ghost shrink-0" disabled={busy === r.id} onclick={() => act(r, 'forget')}>Forget</button>
				</li>
			{:else}
				<li><Empty icon="icon-[lucide--archive]" title="No left rooms" hint="Rooms you leave show up here, so you can rejoin or forget them." /></li>
			{/each}
		{/if}
	</ul>
</Dialog>
