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

	/** Bubbles or rows; until one is picked, bubbles on a phone and rows on a wider screen. */
	messageLayout = $state<'auto' | 'bubbles' | 'rows'>(load('prefs.messageLayout', 'auto'));
	/** Bubble colours: yours, and everyone else's (ids from MINE and THEIRS). */
	bubbleMine = $state<string>(load('prefs.bubbleMine', 'ink'));
	bubbleTheirs = $state<string>(load('prefs.bubbleTheirs', 'grey'));

	constructor() {
		applyBubbles(this.bubbleMine, this.bubbleTheirs);
	}

	set<K extends 'linkPreviews' | 'linkPreviewsEncrypted' | 'notifications' | 'sound' | 'messageLayout' | 'bubbleMine' | 'bubbleTheirs'>(key: K, value: this[K]) {
		this[key] = value;
		save(`prefs.${key}`, value);
		if (key === 'bubbleMine' || key === 'bubbleTheirs') applyBubbles(this.bubbleMine, this.bubbleTheirs);
	}
}

/** Your bubbles: solid. `bg` and `fg` are CSS colours. */
export const MINE = [
	{ id: 'ink', name: 'Theme', bg: 'var(--color-mine)', fg: 'var(--color-mine-fg)' },
	{ id: 'accent', name: 'Accent', bg: 'var(--color-accent)', fg: 'var(--color-accent-fg)' },
	{ id: 'blue', name: 'Blue', bg: '#0a84ff', fg: '#fff' },
	{ id: 'green', name: 'Green', bg: '#30b257', fg: '#fff' },
	{ id: 'teal', name: 'Teal', bg: '#1a9fb0', fg: '#fff' },
	{ id: 'purple', name: 'Purple', bg: '#8e5cf7', fg: '#fff' },
	{ id: 'pink', name: 'Pink', bg: '#f23d6b', fg: '#fff' },
	{ id: 'orange', name: 'Orange', bg: '#f5820b', fg: '#fff' }
] as const;
/** Everyone else's: soft, so yours stand out. */
export const THEIRS = [
	{ id: 'grey', name: 'Grey', bg: 'var(--color-raised)', fg: 'var(--color-fg)' },
	{ id: 'blue', name: 'Blue', bg: 'light-dark(#e3eeff, #1b2840)', fg: 'var(--color-fg)' },
	{ id: 'green', name: 'Green', bg: 'light-dark(#e2f5e7, #18301f)', fg: 'var(--color-fg)' },
	{ id: 'teal', name: 'Teal', bg: 'light-dark(#dff4f6, #152e32)', fg: 'var(--color-fg)' },
	{ id: 'purple', name: 'Purple', bg: 'light-dark(#ede6ff, #261d3d)', fg: 'var(--color-fg)' },
	{ id: 'pink', name: 'Pink', bg: 'light-dark(#ffe6ec, #3a1b24)', fg: 'var(--color-fg)' },
	{ id: 'sand', name: 'Sand', bg: 'light-dark(#f3ece0, #2e2920)', fg: 'var(--color-fg)' },
	{ id: 'outline', name: 'Outline', bg: 'transparent', fg: 'var(--color-fg)' }
] as const;

function applyBubbles(mine: string, theirs: string) {
	if (typeof document === 'undefined') return;
	const m = MINE.find((x) => x.id === mine) ?? MINE[0];
	const t = THEIRS.find((x) => x.id === theirs) ?? THEIRS[0];
	const st = document.documentElement.style;
	st.setProperty('--bubble-mine', m.bg);
	st.setProperty('--bubble-mine-fg', m.fg);
	st.setProperty('--bubble-theirs', t.bg);
	st.setProperty('--bubble-theirs-fg', t.fg);
	st.setProperty('--bubble-theirs-ring', t.id === 'outline' ? 'inset 0 0 0 1px var(--color-line-strong)' : 'none');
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
