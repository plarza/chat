// What kind of screen the page is on.

/** A touch screen: gestures and sheets rather than hover toolbars and popovers. */
export const touch = typeof matchMedia === 'function' && matchMedia('(pointer: coarse)').matches;

/** A phone-sized screen, where the room list and a conversation are one stack. */
export const narrow = () => typeof matchMedia === 'function' && matchMedia('(max-width: 767px)').matches;

/** A light tick under the finger, where the browser can make one (Android). */
export function haptic() {
	if (touch) navigator.vibrate?.(8);
}

/**
 * The on-screen keyboard's height as `--keyboard` on the page, and `data-keyboard` while it's up:
 * Safari lays the page out as if there were no keyboard and slides it up instead, which would push
 * the header off the top. The page shrinks to the space above the keyboard instead. (Chrome on
 * Android resizes the page itself, with the viewport's `interactive-widget`.)
 */
export function trackKeyboard() {
	const vv = window.visualViewport;
	if (!vv || !touch) return;
	const root = document.documentElement;
	let last = -1;
	const update = () => {
		const h = Math.max(0, Math.round(innerHeight - vv.height));
		if (h === last) return;
		last = h;
		root.style.setProperty('--keyboard', `${h}px`);
		root.toggleAttribute('data-keyboard', h > 80);
		// Safari scrolled the page to show the field: the page now fits, so back to the top.
		if (h > 0) requestAnimationFrame(() => scrollTo(0, 0));
	};
	vv.addEventListener('resize', update);
	update();
}
