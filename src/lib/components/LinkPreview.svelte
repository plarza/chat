<script lang="ts" module>
	import { api } from '#lib/client/api.ts';

	interface Preview {
		title?: string;
		description?: string;
		site?: string;
		image?: string;
		imageWidth?: number;
		imageHeight?: number;
	}

	const cache = new Map<string, Promise<Preview | undefined>>();

	function fetchPreview(url: string): Promise<Preview | undefined> {
		let p = cache.get(url);
		if (!p) {
			const q = `?url=${encodeURIComponent(url)}`;
			p = api
				.get(`/_matrix/client/v1/media/preview_url${q}`)
				.catch(() => api.get(`/_matrix/media/v3/preview_url${q}`))
				.then((og: Record<string, any>) => {
					const preview: Preview = {
						title: og['og:title'],
						description: og['og:description'],
						site: og['og:site_name'],
						image: typeof og['og:image'] === 'string' && og['og:image'].startsWith('mxc://') ? og['og:image'] : undefined,
						imageWidth: og['og:image:width'],
						imageHeight: og['og:image:height']
					};
					return preview.title || preview.description ? preview : undefined;
				})
				.catch(() => undefined);
			cache.set(url, p);
		}
		return p;
	}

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
		let live = true;
		const stop = whenNear(el, () =>
			fetchPreview(url).then((p) => {
				if (!live) return;
				preview = p;
				// A wide picture across the card at its width (an avatar-sized thumbnail would blur), else a small square.
				const wide = !!p?.imageWidth && p.imageWidth >= 400;
				if (p?.image) (wide ? mediaUrl(p.image, { width: 440, height: 232 }) : avatarUrl(p.image, 64)).then((u) => live && (image = u)).catch(() => {});
			})
		);
		return () => {
			live = false;
			stop();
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
