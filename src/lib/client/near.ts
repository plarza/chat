// All lists share one observer. Images need the first intersection only, while presence
// subscriptions should stop when a row scrolls out of range.
const watching = new Map<Element, (near: boolean) => void>();
let io: IntersectionObserver | undefined;

export function observeNear(el: Element, change: (near: boolean) => void): () => void {
	io ??= new IntersectionObserver(
		(entries) => {
			for (const e of entries) watching.get(e.target)?.(e.isIntersecting);
		},
		{ rootMargin: '600px' }
	);
	watching.set(el, change);
	io.observe(el);
	return () => {
		if (watching.get(el) !== change) return;
		watching.delete(el);
		io?.unobserve(el);
	};
}

export function whenNear(el: Element, fn: () => void): () => void {
	const stop = observeNear(el, (near) => {
		if (!near) return;
		stop();
		fn();
	});
	return stop;
}
