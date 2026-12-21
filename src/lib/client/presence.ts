// Tells the worker you're here: a key, a click, a scroll or coming back to the tab, at most every
// half minute. The worker keeps you online while any tab does, and away after five minutes.
import { sdk } from './bridge.ts';
import { people } from './people.svelte.ts';
import { session } from './state.svelte.ts';

let last = 0;
function active() {
	if (document.visibilityState !== 'visible' || Date.now() - last < 30_000) return;
	last = Date.now();
	const id = session.value.userId;
	sdk.presenceActive().then(() => { if (session.value.userId === id) people.refreshOwn(id); }, () => {});
}

export function trackPresence() {
	const events = ['pointerdown', 'keydown', 'wheel', 'touchstart', 'focus'] as const;
	for (const e of events) addEventListener(e, active, { passive: true, capture: true });
	document.addEventListener('visibilitychange', active);
	active();
	return () => {
		last = 0;
		for (const e of events) removeEventListener(e, active, { capture: true });
		document.removeEventListener('visibilitychange', active);
	};
}
