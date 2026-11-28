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
	}
</script>

<script lang="ts">
	import { avatarUrl } from '#lib/client/media.ts';

	let { url }: { url: string } = $props();

	let preview = $state<Preview>();
	let image = $state<string>();
	let el = $state<HTMLElement>();

	// Fetch once the message scrolls near the view.
	$effect(() => {
		if (!el) return;
		const io = new IntersectionObserver(
			([e]) => {
				if (!e.isIntersecting) return;
				io.disconnect();
				fetchPreview(url).then((p) => {
					preview = p;
					if (p?.image) avatarUrl(p.image, p.imageWidth && p.imageWidth >= 400 ? 800 : 96).then((u) => (image = u)).catch(() => {});
				});
			},
			{ rootMargin: '400px 0px' }
		);
		io.observe(el);
		return () => io.disconnect();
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
		<a
			class="mt-1.5 flex max-w-[480px] gap-3 overflow-hidden rounded-lg border border-line border-l-[3px] border-l-accent/60 bg-sunken p-3 transition-colors hover:border-line-strong {large ? 'flex-col' : ''}"
			href={url}
			target="_blank"
			rel="noreferrer noopener"
		>
			<span class="min-w-0 flex-1">
				<span class="block truncate text-xs text-muted">{preview.site ?? host}</span>
				{#if preview.title}<span class="mt-0.5 line-clamp-2 block text-[15px] leading-snug font-semibold text-accent">{preview.title}</span>{/if}
				{#if preview.description}<span class="mt-1 line-clamp-3 block text-sm leading-snug text-fg/80">{preview.description}</span>{/if}
			</span>
			{#if image}
				<img src={image} alt="" class={large ? 'max-h-64 w-full rounded-md object-cover' : 'size-20 shrink-0 rounded-md object-cover'} />
			{/if}
		</a>
	{/if}
</div>
