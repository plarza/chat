/** Modifier keys held right now, for controls that change while one is down. */
export const held = $state({ shift: false });

if (typeof window !== 'undefined') {
	const set = (e: KeyboardEvent) => (held.shift = e.shiftKey);
	window.addEventListener('keydown', set);
	window.addEventListener('keyup', set);
	// Let go of everything when the window loses focus: the keyup would never come.
	window.addEventListener('blur', () => (held.shift = false));
}
