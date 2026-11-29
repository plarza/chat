// Appearance: the mode (system, light or dark) and which theme each mode uses.

import { reportTheme } from './native.ts';

/** Tell the iOS app once the new colours are on screen. */
const report = () => requestAnimationFrame(reportTheme);

export type Mode = 'system' | 'light' | 'dark';

/** Swatches for the settings previews: rail, sidebar, main, raised, text, accent. */
export const LIGHT_THEMES = [
	{ id: 'default', name: 'Default', swatch: ['#ffffff', '#ffffff', '#ffffff', '#f1f1f4', '#1d1d1f', '#1d1d1f'] },
	{ id: 'github', name: 'GitHub Light', swatch: ['#ffffff', '#ffffff', '#ffffff', '#eff2f5', '#1f2328', '#0969da'] },
	{ id: 'latte', name: 'Catppuccin Latte', swatch: ['#eff1f5', '#eff1f5', '#eff1f5', '#dce0e8', '#4c4f69', '#8839ef'] },
	{ id: 'tokyo', name: 'Tokyo Night Day', swatch: ['#e1e2e7', '#e1e2e7', '#e1e2e7', '#d0d3de', '#3760bf', '#2e7de9'] }
] as const;

export const DARK_THEMES = [
	{ id: 'default', name: 'Default', swatch: ['#0f0f11', '#0f0f11', '#0f0f11', '#232326', '#f2f2f7', '#f2f2f7'] },
	{ id: 'oled', name: 'OLED', swatch: ['#000000', '#000000', '#000000', '#141416', '#f4f4f5', '#f4f4f5'] },
	{ id: 'mocha', name: 'Catppuccin Mocha', swatch: ['#1e1e2e', '#1e1e2e', '#1e1e2e', '#313244', '#cdd6f4', '#cba6f7'] },
	{ id: 'tokyo', name: 'Tokyo Night', swatch: ['#1a1b26', '#1a1b26', '#1a1b26', '#292e42', '#c0caf5', '#7aa2f7'] }
] as const;

/** Accent colours. `theme` keeps the theme's own (Tokyo Night's blue, for one). */
/** The palette every colour choice offers (accent, name colour): eleven, then a custom one. */
export const PALETTE = [
	{ id: '#ff3b30', name: 'Red' },
	{ id: '#ff9500', name: 'Orange' },
	{ id: '#ffcc00', name: 'Yellow' },
	{ id: '#34c759', name: 'Green' },
	{ id: '#00c7be', name: 'Mint' },
	{ id: '#30b0c7', name: 'Teal' },
	{ id: '#0a84ff', name: 'Blue' },
	{ id: '#5865f2', name: 'Blurple' },
	{ id: '#af52de', name: 'Purple' },
	{ id: '#ff2d55', name: 'Pink' },
	{ id: '#a2845e', name: 'Brown' }
] as const;
export const ACCENTS = PALETTE;
/** Until you pick one, the accent is the theme's own (the default theme's is blurple). */
export const DEFAULT_ACCENT = 'theme';

/** Black or white, whichever reads better on the colour. */
export function onColor(hex: string, min = 4.5) {
	const n = parseInt(hex.slice(1), 16);
	const lin = (c: number) => ((c /= 255) <= 0.03928 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4);
	const L = 0.2126 * lin(n >> 16) + 0.7152 * lin((n >> 8) & 255) + 0.0722 * lin(n & 255);
	// White unless it falls short of `min` (4.5:1 for small text; 3:1 for bubbles, like texting apps).
	return 1.05 / (L + 0.05) >= min ? '#ffffff' : '#0b0b0c';
}

/** The dark-mode accent, in sRGB: 84% the colour, 16% white (close to the CSS mix). */
function lift(hex: string) {
	const n = parseInt(hex.slice(1), 16);
	const ch = (v: number) => Math.round(v * 0.84 + 255 * 0.16).toString(16).padStart(2, '0');
	return `#${ch(n >> 16)}${ch((n >> 8) & 255)}${ch(n & 255)}`;
}

/** Applied before the app loads too (app.html), so there's no flash of the default. */
export function applyAccent(accent: string) {
	const s = document.documentElement.style;
	if (!/^#[0-9a-f]{6}$/i.test(accent)) {
		s.removeProperty('--user-accent');
		s.removeProperty('--user-accent-fg');
		return;
	}
	s.setProperty('--user-accent', `light-dark(${accent}, color-mix(in oklab, ${accent} 84%, white))`);
	s.setProperty('--user-accent-fg', `light-dark(${onColor(accent)}, ${onColor(lift(accent))})`);
}

function read(key: string, fallback: string) {
	try {
		return localStorage.getItem(key) ?? fallback;
	} catch {
		return fallback;
	}
}
function write(key: string, value: string) {
	try {
		localStorage.setItem(key, value);
	} catch {}
}

class Theme {
	mode = $state<Mode>(read('theme', 'system') as Mode);
	light = $state(read('theme.light', 'default'));
	dark = $state(read('theme.dark', 'default'));
	accent = $state(read('theme.accent', DEFAULT_ACCENT));

	setAccent(accent: string) {
		this.accent = accent;
		write('theme.accent', accent);
		applyAccent(accent);
		report();
	}

	setMode(m: Mode) {
		this.mode = m;
		write('theme', m);
		const r = document.documentElement;
		if (m === 'system') delete r.dataset.theme;
		else r.dataset.theme = m;
		report();
	}
	/** Picking a theme brings its colour along, unless an accent of your own was chosen. */
	private followTheme() {
		if (this.accent === '#5865f2') this.setAccent('theme');
	}
	setLight(id: string) {
		this.followTheme();
		this.light = id;
		write('theme.light', id);
		const r = document.documentElement;
		if (id === 'default') delete r.dataset.light;
		else r.dataset.light = id;
		report();
	}
	setDark(id: string) {
		this.followTheme();
		this.dark = id;
		write('theme.dark', id);
		const r = document.documentElement;
		if (id === 'default') delete r.dataset.dark;
		else r.dataset.dark = id;
		report();
	}
}

export const theme = new Theme();
