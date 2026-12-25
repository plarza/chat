// Exits, in Svelte transitions. These run as web animations, so the stylesheet's
// reduced-motion rule doesn't reach them: each checks the preference itself.

const ease = (t: number) => 1 - Math.pow(1 - t, 3);

function reduced() {
	return typeof matchMedia !== 'undefined' && matchMedia('(prefers-reduced-motion: reduce)').matches;
}

/** Fade and settle away: popovers and floating buttons. */
export function vanish(_node: Element, { duration = 110, y = 0, scale = 0.97 }: { duration?: number; y?: number; scale?: number } = {}) {
	return {
		duration: reduced() ? 0 : duration,
		easing: ease,
		css: (t: number) => `opacity:${t};transform:translateY(${(1 - t) * y}px) scale(${scale + (1 - scale) * t})`
	};
}

/** A pane leaving: back off to the right on a phone (unless a swipe already took it), a quick fade beside the room. */
export function paneOut(node: HTMLElement) {
	const phone = matchMedia('(max-width: 767px)').matches;
	// Swiped away: it's already off the screen.
	const swiped = !!node.style.transform && node.style.transform !== 'none';
	const duration = reduced() || swiped ? 0 : phone ? 280 : 120;
	return {
		duration,
		easing: phone ? (t: number) => 1 - Math.pow(1 - t, 3) : ease,
		css: phone ? (t: number) => `transform:translateX(${(1 - t) * 100}%)` : (t: number) => `opacity:${t};transform:translateX(${(1 - t) * 10}px)`
	};
}

/** A popover that's a sheet on a phone: down off the screen as a sheet, a fade otherwise. */
export function sheetOrVanish(node: Element, sheet: boolean) {
	if (!sheet) return vanish(node);
	return { duration: reduced() ? 0 : 260, easing: ease, css: (t: number) => `transform:translateY(${(1 - t) * 100}%)` };
}

/**
 * A few-way choice whose highlight slides to the chosen option. The chosen button is the one with
 * aria-pressed="true"; its own highlight styles stay as the look without script, and are hidden
 * once the sliding one is in place.
 */
export function segmented(node: HTMLElement) {
	const thumb = document.createElement('span');
	thumb.className = 'seg-thumb';
	thumb.setAttribute('aria-hidden', 'true');
	node.prepend(thumb);
	node.dataset.seg = '';
	let last: { x: number; w: number } | undefined;

	const place = () => {
		const on = node.querySelector<HTMLElement>(':scope > button[aria-pressed="true"]');
		if (!on || !on.offsetWidth) {
			thumb.style.opacity = '0';
			last = undefined;
			return;
		}
		const x = on.offsetLeft;
		const w = on.offsetWidth;
		if (last && last.x === x && last.w === w) return;
		thumb.style.opacity = '1';
		thumb.style.left = `${x}px`;
		thumb.style.width = `${w}px`;
		if (last && !reduced()) {
			thumb.animate([{ transform: `translateX(${last.x - x}px) scaleX(${last.w / w})` }, { transform: 'none' }], {
				duration: 260,
				easing: 'cubic-bezier(0.32, 0.72, 0, 1)'
			});
		}
		last = { x, w };
	};

	place();
	const mo = new MutationObserver(place);
	mo.observe(node, { subtree: true, attributes: true, attributeFilter: ['aria-pressed'], childList: true });
	const ro = new ResizeObserver(() => {
		last = undefined;
		place();
	});
	ro.observe(node);
	return {
		destroy() {
			mo.disconnect();
			ro.disconnect();
			thumb.remove();
			delete node.dataset.seg;
		}
	};
}
