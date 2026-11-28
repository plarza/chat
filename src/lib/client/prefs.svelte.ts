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
	/** The notification sound (older versions stored on/off). */
	sound = $state<Sound>(((v: unknown) => (v === false ? 'none' : v === true || !SOUNDS.some((s) => s.id === v) ? 'ping' : (v as Sound)))(load('prefs.sound', 'ping')));

	/** Bubbles or rows; automatic picks bubbles on a phone and rows on a wider screen. */
	messageLayout = $state<'auto' | 'bubbles' | 'rows'>(load('prefs.messageLayout', 'auto'));

	set<K extends 'linkPreviews' | 'linkPreviewsEncrypted' | 'notifications' | 'sound' | 'messageLayout'>(key: K, value: this[K]) {
		this[key] = value;
		save(`prefs.${key}`, value);
	}
}

export const prefs = new Prefs();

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
