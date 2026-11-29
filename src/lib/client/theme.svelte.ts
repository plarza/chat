// Appearance: the mode (system, light or dark) and which theme each mode uses.

import { reportTheme } from './native.ts';

/** Tell the iOS app once the new colours are on screen. */
const report = () => requestAnimationFrame(reportTheme);

export type Mode = 'system' | 'light' | 'dark';

/** Swatches for the settings previews: rail, sidebar, main, raised, text, accent. */
export const LIGHT_THEMES = [
	{ id: 'default', name: 'Default', swatch: ['#ffffff', '#ffffff', '#ffffff', '#f1f1f4', '#1d1d1f', '#1d1d1f'] },
	{ id: 'dawn', name: 'Rosé Pine Dawn', swatch: ['#faf4ed', '#faf4ed', '#faf4ed', '#f2e9e1', '#575279', '#b4637a'] },
	{ id: 'everforest', name: 'Everforest', swatch: ['#fdf6e3', '#fdf6e3', '#fdf6e3', '#efebd4', '#5c6a72', '#35a77c'] },
	{ id: 'ayu', name: 'Ayu Light', swatch: ['#fcfcfc', '#fcfcfc', '#fcfcfc', '#eef0f2', '#5c6166', '#fa8d3e'] }
] as const;

export const DARK_THEMES = [
	{ id: 'default', name: 'Default', swatch: ['#0f0f11', '#0f0f11', '#0f0f11', '#232326', '#f2f2f7', '#f2f2f7'] },
	{ id: 'oled', name: 'OLED', swatch: ['#000000', '#000000', '#000000', '#141416', '#f4f4f5', '#f4f4f5'] },
	{ id: 'rosepine', name: 'Rosé Pine', swatch: ['#191724', '#191724', '#191724', '#26233a', '#e0def4', '#ebbcba'] },
	{ id: 'kanagawa', name: 'Kanagawa', swatch: ['#1f1f28', '#1f1f28', '#1f1f28', '#2a2a37', '#dcd7ba', '#7e9cd8'] },
	{ id: 'gruvbox', name: 'Gruvbox', swatch: ['#282828', '#282828', '#282828', '#3c3836', '#d4be98', '#d8a657'] },
	{ id: 'nord', name: 'Nord', swatch: ['#2e3440', '#2e3440', '#2e3440', '#3b4252', '#eceff4', '#88c0d0'] }
] as const;

/** Accent colours. `theme` keeps the theme's own (Tokyo Night's blue, for one). */
/** The palette every colour choice offers: eleven colours, a dark and a light neutral, then a custom one. */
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
	{ id: '#a2845e', name: 'Brown' },
	{ id: '#2c2c2e', name: 'Graphite' },
	{ id: '#d1d1d6', name: 'Silver' }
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

/** A saved theme that's since been removed is the default. */
function known(list: readonly { id: string }[], id: string) {
	return list.some((t) => t.id === id) ? id : 'default';
}

class Theme {
	mode = $state<Mode>(read('theme', 'system') as Mode);
	light = $state(known(LIGHT_THEMES, read('theme.light', 'default')));
	dark = $state(known(DARK_THEMES, read('theme.dark', 'default')));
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
