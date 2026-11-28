<script lang="ts">
	import { sdk } from '#lib/client/bridge.ts';
	import { shortcodeFrom, type PackContent, type PackImage, type Usage } from '#lib/client/emotes.svelte.ts';
	import MxcImage from './MxcImage.svelte';
	import { toast } from './Toast.svelte';
	import { confirmAction } from '#lib/client/feedback.svelte.ts';

	let { content, editable, onsave }: { content: PackContent; editable: boolean; onsave: (content: PackContent) => Promise<void> } = $props();

	let input = $state<HTMLInputElement>();
	let uploading = $state(0);
	const entries = $derived(Object.entries(content.images ?? {}));

	async function save(next: PackContent) {
		try {
			await onsave(next);
		} catch (e) {
			toast((e as Error).message, 'danger');
		}
	}

	const clone = () => structuredClone($state.snapshot(content)) as PackContent;

	async function upload(list: FileList) {
		// Copied first: clearing the input empties the live FileList.
		const files = [...list];
		const next = clone();
		next.images ??= {};
		uploading = files.length;
		try {
			for (const file of files) {
				const bitmap = await createImageBitmap(file).catch(() => undefined);
				const url = await sdk.uploadMedia({ data: await file.arrayBuffer(), mimetype: file.type });
				let code = shortcodeFrom(file.name);
				for (let i = 2; next.images[code]; i++) code = `${shortcodeFrom(file.name)}_${i}`;
				next.images[code] = { url, body: code, info: { mimetype: file.type, size: file.size, w: bitmap?.width, h: bitmap?.height } };
				uploading--;
			}
			await save(next);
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
		void save(next);
	}

	function usageOf(img: PackImage): Usage[] {
		return img.usage?.length ? img.usage : (content.pack?.usage?.length ? content.pack.usage : ['emoticon', 'sticker']);
	}
	function toggleUsage(code: string, u: Usage) {
		const next = clone();
		const img = next.images![code];
		const now = usageOf(img);
		const want = now.includes(u) ? now.filter((x) => x !== u) : [...now, u];
		if (!want.length) return;
		img.usage = want;
		void save(next);
	}

	async function remove(code: string) {
		if (!(await confirmAction({ title: `Delete :${code}:?`, body: 'Messages that used it keep showing it.', action: 'Delete' }))) return;
		const next = clone();
		delete next.images![code];
		void save(next);
	}
</script>

<div class="settings-group">
	{#each entries as [code, img] (code)}
		<div class="setting">
			<span class="flex min-w-0 items-center gap-3">
				<MxcImage mxc={img.url} size={64} alt=":{code}:" class="size-10 shrink-0 object-contain" />
				{#if editable}
					<span class="flex h-8 min-w-0 items-center rounded-md border border-transparent px-1.5 text-muted focus-within:border-accent hover:border-line-strong">
						:<input class="w-36 min-w-0 bg-transparent text-fg outline-none" value={code} spellcheck="false" onchange={(e) => rename(code, e.currentTarget.value)} />:
					</span>
				{:else}
					<span class="truncate text-muted">:<span class="text-fg">{code}</span>:</span>
				{/if}
			</span>
			<span class="flex shrink-0 items-center gap-1">
				{#each [['emoticon', 'Emoji'], ['sticker', 'Sticker']] as const as [u, label] (u)}
					{@const on = usageOf(img).includes(u)}
					<button
						class="h-7 rounded-full px-2.5 text-xs font-medium transition-colors disabled:cursor-default {on ? 'bg-accent-soft text-accent' : 'text-subtle hover:text-fg'}"
						disabled={!editable}
						aria-pressed={on}
						onclick={() => toggleUsage(code, u)}>{label}</button
					>
				{/each}
				{#if editable}
					<button class="icon-btn size-8 hover:text-danger" aria-label="Delete :{code}:" onclick={() => remove(code)}><span class="icon-[lucide--trash-2] size-4"></span></button>
				{/if}
			</span>
		</div>
	{:else}
		<p class="px-4 py-8 text-center text-sm text-subtle">No images yet</p>
	{/each}
	{#if editable}
		<div class="setting">
			<span class="text-sm text-muted">PNG, GIF or WebP. The file name becomes the shortcode.</span>
			<button class="btn-soft shrink-0" disabled={uploading > 0} onclick={() => input?.click()}>
				{#if uploading}<span class="icon-[lucide--loader-circle] size-4 animate-spin"></span>{:else}<span class="icon-[lucide--upload] size-4"></span>{/if}Upload
			</button>
			<input bind:this={input} type="file" accept="image/*" multiple hidden onchange={(e) => e.currentTarget.files?.length && (upload(e.currentTarget.files), (e.currentTarget.value = ''))} />
		</div>
	{/if}
</div>
