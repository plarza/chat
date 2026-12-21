<script lang="ts" module>
	import { api } from '#lib/client/api.ts';
	import { onForget } from '#lib/client/cache.ts';
	import { PreviewQueue, whileMounted } from '#lib/client/previews.ts';

	interface Preview {
		title?: string;
		description?: string;
		site?: string;
		image?: string;
		imageWidth?: number;
		imageHeight?: number;
	}

	const previews = new PreviewQueue<Preview>(async (url, signal) => {
		const q = `?url=${encodeURIComponent(url)}`;
		const og = await api.get(`/_matrix/client/v1/media/preview_url${q}`)
			.catch(() => {
				signal.throwIfAborted();
				return api.get(`/_matrix/media/v3/preview_url${q}`);
			});
		const preview: Preview = {
			title: og['og:title'],
			description: og['og:description'],
			site: og['og:site_name'],
			image: typeof og['og:image'] === 'string' && og['og:image'].startsWith('mxc://') ? og['og:image'] : undefined,
			imageWidth: og['og:image:width'],
			imageHeight: og['og:image:height']
		};
		return preview.title || preview.description ? preview : undefined;
	});

	onForget.add(() => previews.clear());

	/** The first web link in a message that's worth previewing. */
	export function previewableLink(body: string): string | undefined {
		for (const m of body.matchAll(/\bhttps?:\/\/[^\s<>]+[^\s<>.,:;"')\]!?]/gi)) {
			const url = m[0];
			if (/^https:\/\/matrix\.to\//i.test(url)) continue;
			// Skip links inside code.
			const before = body.slice(0, m.index);
			if ((before.match(/`/g)?.length ?? 0) % 2 === 1) continue;
			return url;
		}
		return undefined;
	}
</script>

<script lang="ts">
	import { avatarUrl, mediaUrl } from '#lib/client/media.ts';
	import { whenNear } from '#lib/client/near.ts';

	let { url }: { url: string } = $props();

	let preview = $state<Preview>();
	let image = $state<string>();
	let el = $state<HTMLElement>();

	// Fetch once the message scrolls near the view.
	$effect(() => {
		if (!el) return;
		const link = url;
		preview = undefined;
		image = undefined;
		let cancel: (() => void) | undefined;
		let cancelImage: (() => void) | undefined;
		const stop = whenNear(el, () => {
			cancel = previews.watch(link, (p) => {
				preview = p;
				if (!p?.image) return;
				const wide = !!p.imageWidth && p.imageWidth >= 400;
				const request = wide ? mediaUrl(p.image, { width: 440, height: 232 }) : avatarUrl(p.image, 64);
				cancelImage = whileMounted(request, (u) => { image = u; });
			});
		});
		return () => {
			stop();
			cancel?.();
			cancelImage?.();
		};
	});

	const large = $derived(!!preview?.imageWidth && preview.imageWidth >= 400 && (!preview.imageHeight || preview.imageWidth / preview.imageHeight > 1.2));
	const host = $derived.by(() => {
		try {
			return new URL(url).hostname.replace(/^www\./, '');
		} catch {
			return url;
		}
	});
</script>

<div bind:this={el}>
	{#if preview}
		<!-- A card on the sunken colour: a wide picture across its top, a small one beside the words. -->
		<a
			class="link-card group/link mt-1.5 flex max-w-[440px] overflow-hidden rounded-[18px] bg-sunken transition-colors hover:bg-active {large ? 'flex-col' : 'items-center gap-3 p-3 pl-3.5'}"
			href={url}
			target="_blank"
			rel="noreferrer noopener"
		>
			{#if image && large}
				<img src={image} alt="" class="animate-fade aspect-[1.91/1] max-h-64 w-full object-cover" />
			{/if}
			<span class="min-w-0 flex-1 {large ? 'px-3.5 pt-2.5 pb-3' : ''}">
				<span class="flex items-center gap-1 truncate text-[12.5px] text-subtle">{preview.site ?? host}</span>
				{#if preview.title}<span class="mt-0.5 line-clamp-2 block text-[14.5px] leading-snug font-semibold text-fg">{preview.title}</span>{/if}
				{#if preview.description}<span class="mt-0.5 line-clamp-2 block text-[13.5px] leading-snug text-muted">{preview.description}</span>{/if}
			</span>
			{#if image && !large}
				<img src={image} alt="" class="animate-fade size-16 shrink-0 rounded-[12px] object-cover" />
			{/if}
		</a>
	{/if}
</div>
