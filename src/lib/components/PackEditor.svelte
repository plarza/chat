<script lang="ts">
	import { sdk } from '#lib/client/bridge.ts';
	import { shortcodeFrom, type PackContent, type PackImage, type Usage } from '#lib/client/emotes.svelte.ts';
	import MxcImage from './MxcImage.svelte';
	import Empty from './Empty.svelte';
	import { toast } from './Toast.svelte';
	import { confirmAction } from '#lib/client/feedback.svelte.ts';

	// A pack as a grid of its images: the first tile adds more (or drop files anywhere on it), and
	// picking one opens it below the grid, to rename, choose where it's offered, or delete.

	let { content, editable, onsave }: { content: PackContent; editable: boolean; onsave: (content: PackContent) => Promise<void> } = $props();

	let input = $state<HTMLInputElement>();
	let uploading = $state(0);
	let dragging = $state(false);
	let open = $state<string>();
	const entries = $derived(Object.entries(content.images ?? {}).sort(([a], [b]) => a.localeCompare(b)));
	const current = $derived(open ? content.images?.[open] : undefined);

	async function save(next: PackContent) {
		try {
			await onsave(next);
		} catch (e) {
			toast((e as Error).message, 'danger');
		}
	}

	const clone = () => structuredClone($state.snapshot(content)) as PackContent;

	async function upload(list: FileList | File[]) {
		// Copied first: clearing the input empties the live FileList.
		const files = [...list].filter((f) => f.type.startsWith('image/'));
		if (!files.length) return;
		const next = clone();
		next.images ??= {};
		uploading = files.length;
		let last: string | undefined;
		try {
			for (const file of files) {
				const bitmap = await createImageBitmap(file).catch(() => undefined);
				const url = await sdk.uploadMedia({ data: await file.arrayBuffer(), mimetype: file.type });
				let code = shortcodeFrom(file.name);
				for (let i = 2; next.images[code]; i++) code = `${shortcodeFrom(file.name)}_${i}`;
				next.images[code] = { url, body: code, info: { mimetype: file.type, size: file.size, w: bitmap?.width, h: bitmap?.height } };
				last = code;
				uploading--;
			}
			await save(next);
			// One new image: open it, to name it.
			if (files.length === 1) open = last;
		} catch (e) {
			toast((e as Error).message, 'danger');
		} finally {
			uploading = 0;
		}
	}

	function rename(code: string, to: string) {
		const clean = shortcodeFrom(to);
		if (!clean || clean === code) return;
		const next = clone();
		if (next.images![clean]) return toast(`:${clean}: is taken`, 'danger');
		next.images = Object.fromEntries(Object.entries(next.images!).map(([k, v]) => (k === code ? [clean, { ...v, body: v.body === code ? clean : v.body }] : [k, v])));
		open = clean;
		void save(next);
	}

	function usageOf(img: PackImage): Usage[] {
		return img.usage?.length ? img.usage : content.pack?.usage?.length ? content.pack.usage : ['emoticon', 'sticker'];
	}
	const kindOf = (img: PackImage) => {
		const u = usageOf(img);
		return u.length > 1 ? 'both' : u[0] === 'sticker' ? 'sticker' : 'emoji';
	};
	function setKind(code: string, kind: 'emoji' | 'sticker' | 'both') {
		const next = clone();
		next.images![code].usage = kind === 'both' ? ['emoticon', 'sticker'] : kind === 'emoji' ? ['emoticon'] : ['sticker'];
		void save(next);
	}

	async function remove(code: string) {
		if (!(await confirmAction({ title: `Delete :${code}:?`, body: 'Messages that used it keep showing it.', action: 'Delete' }))) return;
		const next = clone();
		delete next.images![code];
		open = undefined;
		void save(next);
	}

	function ondrop(e: DragEvent) {
		e.preventDefault();
		dragging = false;
		if (editable && e.dataTransfer?.files.length) void upload(e.dataTransfer.files);
	}
</script>

{#if !editable && !entries.length}
	<!-- Nothing here, and nothing you can add: say so plainly, without an empty frame. -->
	<Empty icon="icon-[lucide--smile-plus]" title="No custom emoji here" hint="People who can change this room’s settings can add some." />
{:else}
<!-- svelte-ignore a11y_no_static_element_interactions -->
<div
	class="pack {dragging ? 'dragging' : ''}"
	ondragover={(e) => editable && (e.preventDefault(), (dragging = true))}
	ondragleave={(e) => !(e.currentTarget as HTMLElement).contains(e.relatedTarget as Node) && (dragging = false)}
	{ondrop}
>
	<div class="grid">
		{#if editable}
			<button class="tile add" disabled={uploading > 0} aria-label="Add images" onclick={() => input?.click()}>
				<span class="pic">
					{#if uploading}<span class="icon-[lucide--loader-circle] size-5 animate-spin"></span>{:else}<span class="icon-[lucide--plus] size-6"></span>{/if}
				</span>
				<span class="code">{uploading ? `Adding ${uploading}…` : 'Add'}</span>
			</button>
			<input bind:this={input} type="file" accept="image/png,image/gif,image/webp,image/jpeg" multiple hidden onchange={(e) => e.currentTarget.files?.length && (upload(e.currentTarget.files), (e.currentTarget.value = ''))} />
		{/if}
		{#each entries as [code, img] (code)}
			<button class="tile {open === code ? 'open' : ''}" aria-pressed={open === code} aria-label=":{code}:" onclick={() => (open = open === code ? undefined : code)}>
				<span class="pic"><MxcImage mxc={img.url} size={96} alt=":{code}:" class="size-12 object-contain" /></span>
				<span class="code">{code}</span>
			</button>
		{/each}
	</div>

	{#if !entries.length && !uploading}
		<p class="hint">Drop images here, or add them with +. PNG, GIF and WebP all work.</p>
	{/if}

	{#if open && current}
		<div class="detail animate-fade">
			<MxcImage mxc={current.url} size={160} alt=":{open}:" class="size-20 shrink-0 object-contain" />
			<div class="min-w-0 flex-1 space-y-3">
				{#if editable}
					<label class="name">
						<span>:</span>
						<input value={open} spellcheck="false" aria-label="Shortcode" onchange={(e) => rename(open!, e.currentTarget.value)} onkeydown={(e) => e.key === 'Enter' && e.currentTarget.blur()} />
						<span>:</span>
					</label>
				{:else}
					<p class="truncate font-medium">:{open}:</p>
				{/if}
				<div class="flex flex-wrap items-center gap-2">
					<span class="seg" role="radiogroup" aria-label="Use as">
						{#each [['emoji', 'Emoji'], ['sticker', 'Sticker'], ['both', 'Both']] as const as [k, label] (k)}
							<button role="radio" aria-checked={kindOf(current) === k} disabled={!editable} onclick={() => setKind(open!, k)}>{label}</button>
						{/each}
					</span>
					{#if editable}
						<button class="btn-ghost ml-auto h-8 px-3 text-danger" onclick={() => remove(open!)}><span class="icon-[lucide--trash-2] size-4"></span>Delete</button>
					{/if}
				</div>
			</div>
		</div>
	{/if}
</div>
{/if}

<style>
	.pack {
		border-radius: 20px;
		background: var(--color-sunken);
		padding: 12px;
		transition: box-shadow 120ms;
	}
	.pack.dragging {
		box-shadow: inset 0 0 0 2px var(--color-accent);
	}
	.grid {
		display: grid;
		grid-template-columns: repeat(auto-fill, minmax(84px, 1fr));
		gap: 4px;
	}
	.tile {
		display: flex;
		min-width: 0;
		flex-direction: column;
		align-items: center;
		gap: 6px;
		padding: 8px 4px 6px;
		border-radius: 14px;
		transition: background-color 100ms;
	}
	.tile:hover {
		background: var(--color-hover);
	}
	.tile.open {
		background: var(--color-active);
	}
	.pic {
		display: grid;
		place-items: center;
		width: 56px;
		height: 56px;
	}
	.add .pic {
		border-radius: 14px;
		border: 1.5px dashed var(--color-line-strong);
		color: var(--color-muted);
	}
	.add:hover .pic {
		color: var(--color-fg);
		border-color: var(--color-muted);
	}
	.code {
		max-width: 100%;
		overflow: hidden;
		text-overflow: ellipsis;
		white-space: nowrap;
		font-size: 12px;
		color: var(--color-muted);
	}
	.add .code {
		color: var(--color-subtle);
	}
	.hint {
		padding: 8px 8px 4px;
		font-size: 13px;
		color: var(--color-subtle);
	}
	.detail {
		display: flex;
		align-items: center;
		gap: 16px;
		margin-top: 10px;
		padding: 14px;
		border-radius: 16px;
		background: var(--color-main);
	}
	.name {
		display: flex;
		height: 36px;
		align-items: center;
		padding: 0 10px;
		border-radius: 10px;
		background: var(--color-sunken);
		color: var(--color-subtle);
		box-shadow: inset 0 0 0 1px transparent;
	}
	.name:focus-within {
		box-shadow: inset 0 0 0 1.5px var(--color-accent);
	}
	.name input {
		min-width: 0;
		flex: 1;
		background: transparent;
		color: var(--color-fg);
		outline: none;
	}
	.seg {
		display: inline-flex;
		gap: 2px;
		padding: 2px;
		border-radius: 999px;
		background: var(--color-sunken);
	}
	.seg button {
		height: 28px;
		padding: 0 12px;
		border-radius: 999px;
		font-size: 13px;
		font-weight: 500;
		color: var(--color-muted);
	}
	.seg button[aria-checked='true'] {
		background: var(--color-fg);
		color: var(--color-main);
	}
	.seg button:disabled {
		cursor: default;
	}
</style>
