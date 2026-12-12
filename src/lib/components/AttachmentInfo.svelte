<script lang="ts">
	// A photo or file in the message being written, opened: what it is, what it says about
	// itself (its EXIF: camera, when, where), and how it goes: made small, or as the original,
	// with or without its metadata.
	import Dialog from './Dialog.svelte';
	import Toggle from './Toggle.svelte';
	import { bridged, canStrip, compresses, smaller, type Pending } from '#lib/client/attachments.ts';
	import { metadata, type Metadata } from '#lib/client/image.ts';

	let { file: p, roomId, onchange, onclose }: { file: Pending; roomId?: string; onchange: (p: Pending) => void; onclose: () => void } = $props();

	/** What goes when it's made small: its size and type, once it's been made. */
	let sent = $state<{ bytes: number; type: string }>();
	$effect(() => {
		const f = p.file;
		if (!compresses(p)) return;
		void (async () => {
			const type = roomId && (await bridged(roomId)) ? 'jpeg' : 'avif';
			const small = await smaller(f, type).catch(() => undefined);
			// As sending does: never larger than what was picked.
			if (small && (small.data.byteLength < f.size || /hei[cf]/.test(f.type))) sent = { bytes: small.data.byteLength, type: type.toUpperCase() };
		})();
	});

	let meta = $state<Metadata>();
	let size = $state<{ width: number; height: number }>();
	let all = $state(false);
	$effect(() => {
		const f = p.file;
		if (p.kind !== 'image') return;
		metadata(f).then((m) => (meta = m));
		createImageBitmap(f, { imageOrientation: 'from-image' }).then(
			(b) => ((size = { width: b.width, height: b.height }), b.close()),
			() => {}
		);
	});

	const bytes = (n: number) => (n < 1e6 ? `${Math.max(1, Math.round(n / 1e3))} KB` : `${(n / 1e6).toFixed(1)} MB`);
	const type = $derived((p.file.type.split('/')[1] ?? p.file.type).replace(/^x-/, '').toUpperCase() || 'File');
	const small = $derived(compresses(p));
	const strips = $derived(canStrip(p));
	const place = (l: { latitude: number; longitude: number }) => `${Math.abs(l.latitude).toFixed(5)}° ${l.latitude < 0 ? 'S' : 'N'}, ${Math.abs(l.longitude).toFixed(5)}° ${l.longitude < 0 ? 'W' : 'E'}`;
</script>

{#snippet row(label: string, value: string)}
	<!-- A long value (a lens's whole name) goes on to a second line rather than losing its end. -->
	<div class="setting !min-h-12 !flex-nowrap text-[15px]">
		<span class="shrink-0 text-muted">{label}</span>
		<span class="min-w-0 text-right [overflow-wrap:anywhere]">{value}</span>
	</div>
{/snippet}

<Dialog title={p.file.name || 'Attachment'} {onclose} width={480}>
	<div class="flex flex-col gap-4">
		{#if p.preview && p.kind === 'image'}
			<!-- The photo in its own shape, as wide as the groups below it when it can be. -->
			<img src={p.preview} alt="" class="mx-auto block max-h-[320px] max-w-full rounded-[18px]" />
		{/if}

		{#if p.kind === 'video'}
			<div class="settings-group">
				<label class="setting cursor-pointer">
					<span class="flex-auto text-[15px]">Original file</span>
					<Toggle label="Original file" checked={!!p.original} onchange={(on) => onchange({ ...p, original: on })} />
				</label>
			</div>
		{/if}

		{#if p.kind === 'image' && (small || strips)}
			<div class="settings-group">
				{#if small}
					<label class="setting cursor-pointer">
						<span class="min-w-0 flex-auto text-[15px]">
							<span class="block">Original file</span>
						</span>
						<Toggle label="Original file" checked={!!p.original} onchange={(on) => onchange({ ...p, original: on })} />
					</label>
				{/if}
				<!-- A photo made small goes without its metadata already: only the original can keep it. -->
				<label class="setting cursor-pointer">
					<span class="min-w-0 flex-auto text-[15px]">
						<span class="block {strips && (p.original || !small) ? '' : 'text-subtle'}">Remove metadata</span>
					</span>
					<Toggle
						label="Remove metadata"
						checked={small && !p.original ? true : !!p.strip}
						disabled={!strips || (small && !p.original)}
						onchange={(on) => onchange({ ...p, strip: on })}
					/>
				</label>
			</div>
		{/if}

		<div class="settings-group">
			{@render row('Type', type)}
			{@render row('Size', bytes(p.file.size))}
			{#if small && !p.original && sent}{@render row('Sent as', `${bytes(sent.bytes)} ${sent.type}`)}{/if}
			{#if size}{@render row('Dimensions', `${size.width} × ${size.height}`)}{/if}
		</div>

		<!-- What it says about itself, apart: with Remove metadata on, none of it goes. -->
		{#if meta && (meta.camera || meta.lens || meta.exposure || meta.taken || meta.location || meta.software)}
			<div>
				<!-- Not going with the photo: shown as what's left behind. -->
				<div class="settings-group transition-opacity {(small && !p.original) || p.strip ? 'opacity-45' : ''}">
					{#if meta?.camera}{@render row('Camera', meta.camera)}{/if}
					{#if meta?.lens}{@render row('Lens', meta.lens)}{/if}
					{#if meta?.exposure}{@render row('Exposure', meta.exposure)}{/if}
					{#if meta?.taken}{@render row('Taken', meta.taken.toLocaleString(undefined, { dateStyle: 'medium', timeStyle: 'short' }))}{/if}
					{#if meta?.location}
						<a class="setting !min-h-12 !flex-nowrap text-[15px]" href={`https://maps.apple.com/?ll=${meta.location.latitude},${meta.location.longitude}`} target="_blank" rel="noreferrer">
							<span class="shrink-0 text-muted">Location</span>
							<span class="min-w-0 text-right [overflow-wrap:anywhere]">{place(meta.location)}</span>
						</a>
					{/if}
					{#if meta?.software}{@render row('Software', meta.software)}{/if}
				</div>
			</div>
		{/if}

		{#if meta?.all.length}
			<div class="settings-group">
				<button class="setting w-full text-[15px]" aria-expanded={all} onclick={() => (all = !all)}>
					<span>All metadata</span>
					<span class="flex items-center text-subtle"><span class="icon-[lucide--chevron-down] size-4 transition-transform {all ? 'rotate-180' : ''}"></span></span>
				</button>
				{#if all}
					{#each meta.all as [k, v] (k)}
						<div class="setting !min-h-9 !flex-nowrap !py-1.5 font-mono text-[12.5px]">
							<span class="shrink-0 text-muted">{k}</span>
							<span class="min-w-0 truncate text-right">{v}</span>
						</div>
					{/each}
				{/if}
			</div>
		{/if}
	</div>
</Dialog>
