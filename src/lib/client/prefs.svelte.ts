import { onColor, theme } from './theme.svelte.ts';
// Per-device preferences, kept in this browser.

function load<T>(key: string, fallback: T): T {
	try {
		const v = localStorage.getItem(key);
		return v === null ? fallback : (JSON.parse(v) as T);
	} catch {
		return fallback;
	}
}
function save(key: string, value: unknown) {
	try {
		localStorage.setItem(key, JSON.stringify(value));
	} catch {}
}

export const SOUNDS = [
	{ id: 'ping', name: 'Ping' },
	{ id: 'chime', name: 'Chime' },
	{ id: 'none', name: 'None' }
] as const;
export type Sound = (typeof SOUNDS)[number]['id'];

class Prefs {
	/** Previews ask the homeserver to fetch the link. */
	linkPreviews = $state(load('prefs.linkPreviews', true));
	/** Off by default: the server would see links from encrypted conversations. */
	linkPreviewsEncrypted = $state(load('prefs.linkPreviewsEncrypted', false));

	/** Desktop notifications, once the browser allows them. */
	notifications = $state(load('prefs.notifications', true));
	/** The notification sound. */
	sound = $state<Sound>(load('prefs.sound', 'ping'));

	/** "Message deleted" where a deleted message was. */
	showDeleted = $state(load('prefs.showDeleted', true));
	/** Lines about the chat itself: who joined or left, name, topic and picture changes. */
	showUpdates = $state(load('prefs.showUpdates', true));

	/** Bubbles or rows; until one is picked, bubbles on a phone and rows on a wider screen. */
	messageLayout = $state<'auto' | 'bubbles' | 'rows'>(load('prefs.messageLayout', 'auto'));
	/** Bubble colours: a theme palette place ('p:red'), a colour (#rrggbb), or 'theme'. */
	bubbleMine = $state<string>(load('prefs.bubbleMine', 'theme'));
	bubbleTheirs = $state<string>(load('prefs.bubbleTheirs', 'theme'));

	set<K extends 'linkPreviews' | 'linkPreviewsEncrypted' | 'showDeleted' | 'showUpdates' | 'notifications' | 'sound' | 'messageLayout' | 'bubbleMine' | 'bubbleTheirs'>(key: K, value: this[K]) {
		this[key] = value;
		save(`prefs.${key}`, value);
	}
}

/**
 * Bubble colours, from the shared palette or a custom one: yours solid, with text that reads on
 * it; everyone else's a soft tint. 'theme' is the theme's own.
 */
function applyBubbles(mine: string | undefined, theirs: string | undefined) {
	if (typeof document === 'undefined') return;
	const st = document.documentElement.style;
	if (mine) {
		st.setProperty('--bubble-mine', mine);
		st.setProperty('--bubble-mine-fg', onColor(mine, 3));
	} else {
		st.removeProperty('--bubble-mine');
		st.removeProperty('--bubble-mine-fg');
	}
	if (theirs) st.setProperty('--bubble-theirs', `color-mix(in oklab, ${theirs} 18%, var(--color-main))`);
	else st.removeProperty('--bubble-theirs');
}

export const prefs = new Prefs();

// Bubble colours follow the theme on screen: a palette pick is that theme's colour.
if (typeof document !== 'undefined')
	$effect.root(() => {
		$effect(() => applyBubbles(theme.resolve(prefs.bubbleMine), theme.resolve(prefs.bubbleTheirs)));
	});

/** Whether messages show as bubbles here: the setting, or for Automatic, whether the screen is narrow. */
class Layout {
	narrow = $state(typeof matchMedia === 'function' && matchMedia('(max-width: 767px)').matches);
	constructor() {
		if (typeof matchMedia === 'function') matchMedia('(max-width: 767px)').addEventListener('change', (e) => (this.narrow = e.matches));
	}
	get bubbles() {
		return prefs.messageLayout === 'bubbles' || (prefs.messageLayout === 'auto' && this.narrow);
	}
}
export const layout = new Layout();
