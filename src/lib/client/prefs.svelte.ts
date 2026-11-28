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

class Prefs {
	/** Previews ask the homeserver to fetch the link. */
	linkPreviews = $state(load('prefs.linkPreviews', true));
	/** Off by default: the server would see links from encrypted conversations. */
	linkPreviewsEncrypted = $state(load('prefs.linkPreviewsEncrypted', false));

	/** Desktop notifications, once the browser allows them. */
	notifications = $state(load('prefs.notifications', true));
	sound = $state(load('prefs.sound', true));

	set<K extends 'linkPreviews' | 'linkPreviewsEncrypted' | 'notifications' | 'sound'>(key: K, value: this[K]) {
		this[key] = value;
		save(`prefs.${key}`, value);
	}
}

export const prefs = new Prefs();
