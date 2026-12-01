<script lang="ts">
	import { sdk } from '#lib/client/bridge.ts';
	import { shortcodeFrom, type PackContent, type PackImage, type Usage } from '#lib/client/emotes.svelte.ts';
	import { confirmAction } from '#lib/client/feedback.svelte.ts';
	import { held } from '#lib/client/keys.svelte.ts';
	import { tip } from '#lib/client/tooltip.ts';
	import { tick } from 'svelte';
	import { touch } from '#lib/client/device.ts';
	import Empty from './Empty.svelte';
	import { openMenu } from './Menu.svelte';
	import MxcImage from './MxcImage.svelte';
	import { toast } from './Toast.svelte';

	// A pack as a list: every image on its own row, renamed in place, its use and delete beside it.
	// Nothing to select first and no panel to find: what you click is what you edit. A search on
	// top for big packs; add with the button or by dropping files anywhere on it.

	let { content, editable, onsave }: { content: PackContent; editable: boolean; onsave: (content: PackContent) => Promise<void> } = $props();

	let fileInput = $state<HTMLInputElement>();
	let list = $state<HTMLElement>();
	let uploads = $state<{ id: number; name: string }[]>([]);
	let dragging = $state(false);
	let query = $state('');
	/** A name that's taken, shown on its row until it's fixed or left. */
	let clash = $state<{ code: string; tried: string }>();

	const entries = $derived(Object.entries(content.images ?? {}).sort(([a], [b]) => a.localeCompare(b)));
	const shown = $derived.by(() => {
		const q = query.trim().toLowerCase().replace(/:/g, '');
		return q ? entries.filter(([code, img]) => code.toLowerCase().includes(q) || img.body?.toLowerCase().includes(q)) : entries;
	});

	async function save(next: PackContent) {
		try {
			await onsave(next);
		} catch (e) {
			toast((e as Error).message, 'danger');
		}
	}

	const clone = () => structuredClone($state.snapshot(content)) as PackContent;

	let uploadId = 0;
	async function upload(files: File[]) {
		files = files.filter((f) => f.type.startsWith('image/'));
		if (!files.length) return;
		const pending = files.map((f) => ({ id: ++uploadId, name: f.name }));
		uploads = [...uploads, ...pending];
		query = '';
		const done: { name: string; image: PackImage }[] = [];
		let failure: Error | undefined;
		for (const [i, file] of files.entries()) {
			try {
				const bitmap = await createImageBitmap(file).catch(() => undefined);
				const url = await sdk.uploadMedia({ data: await file.arrayBuffer(), mimetype: file.type });
				done.push({ name: shortcodeFrom(file.name), image: { url, info: { mimetype: file.type, size: file.size, w: bitmap?.width, h: bitmap?.height } } });
				bitmap?.close();
			} catch (e) {
				failure = e as Error;
			}
			uploads = uploads.filter((u) => u.id !== pending[i].id);
		}
		if (failure) toast(failure.message, 'danger');
		if (!done.length) return;
		// The pack as it is now, not as it was before the uploads: it may have changed meanwhile.
		const next = clone();
		next.images ??= {};
		const added: string[] = [];
		for (const { name, image } of done) {
			let code = name;
			for (let n = 2; next.images[code]; n++) code = `${name}_${n}`;
			next.images[code] = { ...image, body: code };
			added.push(code);
		}
		await save(next);
		// Name the first one now: its field takes focus with the name selected.
		await focusName(added[0], true);
	}

	async function focusName(code: string, select = false) {
		await tick();
		const input = list?.querySelector<HTMLInputElement>(`input[data-code="${CSS.escape(code)}"]`);
		if (!input) return;
		input.scrollIntoView({ block: 'nearest', behavior: 'smooth' });
		input.focus();
		if (select) input.select();
	}

	function rename(code: string, input: HTMLInputElement) {
		const clean = shortcodeFrom(input.value);
		if (!clean || clean === code) {
			input.value = code;
			clash = undefined;
			return;
		}
		if (content.images?.[clean]) {
			clash = { code, tried: clean };
			input.value = code;
			toast(`:${clean}: is taken`, 'danger');
			return;
		}
		clash = undefined;
		const next = clone();
		next.images = Object.fromEntries(Object.entries(next.images!).map(([k, v]) => (k === code ? [clean, { ...v, body: v.body === code ? clean : v.body }] : [k, v])));
		void save(next);
	}

	function usageOf(img: PackImage): Usage[] {
		return img.usage?.length ? img.usage : content.pack?.usage?.length ? content.pack.usage : ['emoticon', 'sticker'];
	}
	type Kind = 'emoji' | 'sticker' | 'both';
	const kindOf = (img: PackImage): Kind => {
		const u = usageOf(img);
		return u.length > 1 ? 'both' : u[0] === 'sticker' ? 'sticker' : 'emoji';
	};
	const KINDS: [Kind, string, string][] = [
		['emoji', 'Emoji', 'icon-[lucide--smile]'],
		['sticker', 'Sticker', 'icon-[lucide--sticker]'],
		['both', 'Both', 'icon-[lucide--layers]']
	];
	function setKind(code: string, kind: Kind) {
		const next = clone();
		next.images![code].usage = kind === 'both' ? ['emoticon', 'sticker'] : kind === 'emoji' ? ['emoticon'] : ['sticker'];
		void save(next);
	}
	function kindMenu(e: MouseEvent, code: string, img: PackImage) {
		const now = kindOf(img);
		openMenu(e, KINDS.map(([k, label, icon]) => ({ label, icon, checked: now === k, action: () => k !== now && setKind(code, k) })), { alignEnd: true });
	}

	async function remove(code: string) {
		// Shift held: gone at once, as with messages.
		if (!held.shift && !(await confirmAction({ title: `Delete :${code}:?`, body: 'Messages that used it keep showing it.', action: 'Delete' }))) return;
		const next = clone();
		delete next.images![code];
		void save(next);
	}

	function ondrop(e: DragEvent) {
		e.preventDefault();
		dragging = false;
		if (editable && e.dataTransfer?.files.length) void upload([...e.dataTransfer.files]);
	}
</script>

{#if !editable && !entries.length}
	<!-- Nothing here, and nothing you can add: say so plainly, without an empty frame. -->
	<Empty icon="icon-[lucide--smile-plus]" title="No custom emoji here" hint="People who can change this room’s settings can add some." />
{:else}
	<!-- svelte-ignore a11y_no_static_element_interactions -->
	<div
		class="pack {dragging ? 'dragging' : ''}"
		ondragover={(e) => editable && e.dataTransfer?.types.includes('Files') && (e.preventDefault(), (dragging = true))}
		ondragleave={(e) => !(e.currentTarget as HTMLElement).contains(e.relatedTarget as Node) && (dragging = false)}
		{ondrop}
	>
		{#if entries.length || uploads.length}
			<div class="bar">
				{#if entries.length > 6}
					<label class="search">
						<span class="icon-[lucide--search] size-4 shrink-0"></span>
						<input placeholder="Search {entries.length} {entries.length === 1 ? 'image' : 'images'}" bind:value={query} spellcheck="false" />
						{#if query}<button class="clear" aria-label="Clear" onclick={() => (query = '')}><span class="icon-[lucide--x] size-3.5"></span></button>{/if}
					</label>
				{:else}
					<span class="count">{entries.length} {entries.length === 1 ? 'image' : 'images'}</span>
				{/if}
				{#if editable}
					<button class="add" onclick={() => fileInput?.click()}><span class="icon-[lucide--image-plus] size-4"></span>Add</button>
				{/if}
			</div>

			<ul class="rows" bind:this={list}>
				{#each uploads as u (u.id)}
					<li class="item uploading">
						<span class="pic"><span class="icon-[lucide--loader-circle] size-4 animate-spin text-subtle"></span></span>
						<span class="min-w-0 flex-1 truncate text-[13.5px] text-subtle">Adding {u.name}…</span>
					</li>
				{/each}
				{#each shown as [code, img] (code)}
					<li class="item">
						<span class="pic"><MxcImage mxc={img.url} size={96} alt=":{code}:" class="size-8 object-contain" /></span>
						{#if editable}
							<label class="name {clash?.code === code ? 'clash' : ''}" title={clash?.code === code ? `:${clash.tried}: is taken` : undefined}>
								<span class="colon">:</span>
								<input
									data-code={code}
									value={code}
									size={Math.max(1, code.length)}
									spellcheck="false"
									autocomplete="off"
									aria-label="Name of :{code}:"
									oninput={(e) => {
										const el = e.currentTarget;
										const clean = el.value.replace(/[^\w-]/g, '_');
										if (clean !== el.value) el.value = clean;
										// The field hugs the name, so its closing colon follows it.
										el.size = Math.max(1, el.value.length);
										if (clash?.code === code) clash = undefined;
									}}
									onchange={(e) => rename(code, e.currentTarget)}
									onkeydown={(e) => {
										if (e.key === 'Enter') e.currentTarget.blur();
										if (e.key === 'Escape') {
											e.stopPropagation();
											e.currentTarget.value = code;
											e.currentTarget.size = Math.max(1, code.length);
											e.currentTarget.blur();
										}
									}}
								/>
								<span class="colon">:</span>
							</label>
							<button class="kind" aria-label="Use :{code}: as" use:tip={'Offered as'} onclick={(e) => kindMenu(e, code, img)}>
								{KINDS.find(([k]) => k === kindOf(img))?.[1]}<span class="icon-[lucide--chevron-down] size-3.5 opacity-60"></span>
							</button>
							<button
								class="delete {held.shift ? 'now' : ''}"
								aria-label={held.shift ? `Delete :${code}: now` : `Delete :${code}:`}
								use:tip={held.shift ? 'Delete now' : 'Delete'}
								onclick={() => remove(code)}
							>
								<span class="icon-[lucide--trash-2] size-4"></span>
							</button>
						{:else}
							<span class="min-w-0 flex-1 truncate text-[14.5px]">:{code}:</span>
							<span class="text-[12.5px] text-subtle">{KINDS.find(([k]) => k === kindOf(img))?.[1]}</span>
						{/if}
					</li>
				{/each}
			</ul>
			{#if query && !shown.length}
				<p class="none">Nothing called “{query.trim()}”</p>
			{/if}
		{:else}
			<Empty icon="icon-[lucide--smile-plus]" title="No custom emoji yet" hint="{touch ? 'Add' : 'Drop'} PNG, GIF or WebP images{touch ? '' : ' here'}, then type :name: in any chat.">
				<button class="btn-soft h-9 px-4 text-[13.5px]" onclick={() => fileInput?.click()}><span class="icon-[lucide--image-plus] size-4"></span>Add images</button>
			</Empty>
		{/if}

		{#if editable}
			<input bind:this={fileInput} type="file" accept="image/png,image/gif,image/webp,image/jpeg" multiple hidden onchange={(e) => e.currentTarget.files?.length && (upload([...e.currentTarget.files]), (e.currentTarget.value = ''))} />
		{/if}

		{#if dragging}
			<div class="drop" aria-hidden="true"><span class="icon-[lucide--image-plus] size-6"></span>Drop to add</div>
		{/if}
	</div>
{/if}

<style>
	.pack {
		position: relative;
		border-radius: 22px;
		background: var(--color-sunken);
		padding: 8px;
	}
	.bar {
		display: flex;
		align-items: center;
		gap: 8px;
		padding: 2px 2px 8px;
	}
	.search {
		display: flex;
		min-width: 0;
		flex: 1;
		height: 36px;
		align-items: center;
		gap: 8px;
		padding: 0 6px 0 12px;
		border-radius: 999px;
		background: var(--color-main);
		color: var(--color-subtle);
	}
	.search:focus-within {
		color: var(--color-fg);
		box-shadow: 0 0 0 2px var(--color-focus, var(--color-accent));
	}
	.search input {
		min-width: 0;
		flex: 1;
		background: transparent;
		font-size: 14px;
		color: var(--color-fg);
		outline: none;
	}
	.search input::placeholder {
		color: var(--color-subtle);
	}
	.clear {
		display: grid;
		width: 24px;
		height: 24px;
		place-items: center;
		border-radius: 999px;
		color: var(--color-subtle);
	}
	@media (hover: hover) {
		.clear:hover {
			background: var(--color-hover);
			color: var(--color-fg);
		}
	}
	.count {
		flex: 1;
		padding-left: 10px;
		font-size: 13px;
		color: var(--color-subtle);
	}
	.add {
		display: inline-flex;
		height: 36px;
		flex-shrink: 0;
		align-items: center;
		gap: 6px;
		padding: 0 14px;
		border-radius: 999px;
		background: var(--color-fg);
		color: var(--color-main);
		font-size: 13.5px;
		font-weight: 500;
	}
	@media (hover: hover) {
		.add:hover {
			filter: brightness(1.12);
		}
	}
	.rows {
		display: flex;
		flex-direction: column;
		gap: 2px;
	}
	.item {
		display: flex;
		min-height: 48px;
		align-items: center;
		gap: 6px;
		padding: 4px 4px 4px 4px;
		border-radius: 16px;
		transition: background-color 100ms;
	}
	@media (hover: hover) {
		.item:hover,
		.item:focus-within {
			background: var(--color-hover);
		}
	}
	.pic {
		display: grid;
		width: 40px;
		height: 40px;
		flex-shrink: 0;
		place-items: center;
	}
	/* The name reads as text until you point at it or click in: then it's a field. */
	.name {
		display: flex;
		min-width: 0;
		flex: 1;
		height: 34px;
		align-items: center;
		padding: 0 8px;
		border-radius: 10px;
		cursor: text;
		transition:
			background-color 100ms,
			box-shadow 100ms;
	}
	@media (hover: hover) {
		.name:hover {
			background: var(--color-main);
		}
	}
	.name:focus-within {
		background: var(--color-main);
		box-shadow: 0 0 0 2px var(--color-focus, var(--color-accent));
	}
	.name.clash {
		box-shadow: 0 0 0 2px var(--color-danger);
	}
	.name input {
		/* Exactly as wide as the name (size is the fallback where this isn't supported). */
		field-sizing: content;
		min-width: 1ch;
		max-width: 100%;
		flex: 0 1 auto;
		background: transparent;
		font-size: 14.5px;
		color: var(--color-fg);
		outline: none;
	}
	.colon {
		color: var(--color-subtle);
		font-size: 14.5px;
	}
	.kind {
		display: inline-flex;
		height: 30px;
		flex-shrink: 0;
		align-items: center;
		gap: 3px;
		padding: 0 8px 0 10px;
		border-radius: 999px;
		font-size: 12.5px;
		font-weight: 500;
		color: var(--color-muted);
	}
	@media (hover: hover) {
		.kind:hover {
			background: var(--color-active);
			color: var(--color-fg);
		}
	}
	.delete {
		display: grid;
		width: 34px;
		height: 34px;
		flex-shrink: 0;
		place-items: center;
		border-radius: 999px;
		color: var(--color-subtle);
	}
	@media (hover: hover) {
		.delete:hover,
		.delete.now {
			background: color-mix(in oklch, var(--color-danger) 12%, transparent);
			color: var(--color-danger);
		}
	}
	/* With a mouse, delete waits for the row to be pointed at or focused; on touch it's always there. */
	@media (hover: hover) and (pointer: fine) {
		.delete {
			opacity: 0;
			transition: opacity 100ms;
		}
		.item:hover .delete,
		.item:focus-within .delete,
		.delete.now {
			opacity: 1;
		}
	}
	.none {
		padding: 16px 8px 10px;
		text-align: center;
		font-size: 13px;
		color: var(--color-subtle);
	}
	.drop {
		position: absolute;
		inset: 0;
		display: flex;
		flex-direction: column;
		align-items: center;
		justify-content: center;
		gap: 8px;
		border-radius: inherit;
		background: color-mix(in oklch, var(--color-main) 88%, transparent);
		box-shadow: inset 0 0 0 2px var(--color-accent);
		color: var(--color-fg);
		font-size: 14px;
		font-weight: 500;
		pointer-events: none;
	}
</style>
