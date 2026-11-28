// "Do this once the element comes near the screen": one IntersectionObserver for the whole app,
// so a list of hundreds of rooms loads the avatars you can see, not all of them.

const waiting = new Map<Element, () => void>();
let io: IntersectionObserver | undefined;

export function whenNear(el: Element, fn: () => void): () => void {
	io ??= new IntersectionObserver(
		(entries) => {
			for (const e of entries) {
				if (!e.isIntersecting) continue;
				const go = waiting.get(e.target);
				waiting.delete(e.target);
				io!.unobserve(e.target);
				go?.();
			}
		},
		{ rootMargin: '600px' }
	);
	waiting.set(el, fn);
	io.observe(el);
	return () => {
		if (waiting.delete(el)) io?.unobserve(el);
	};
}
