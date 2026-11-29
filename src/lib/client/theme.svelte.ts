// Appearance: the mode (system, light or dark) and which theme each mode uses.

import { reportTheme } from './native.ts';

/** Tell the iOS app once the new colours are on screen. */
const report = () => requestAnimationFrame(reportTheme);

export type Mode = 'system' | 'light' | 'dark';

/** Swatches for the settings previews: rail, sidebar, main, raised, text, accent. */
export const LIGHT_THEMES = [
	{ id: 'default', name: 'Default', swatch: ['#ebebef', '#f5f5f7', '#ffffff', '#ededef', '#1d1d1f', '#5865f2'] },
	{ id: 'tokyo', name: 'Tokyo Night Day', swatch: ['#c8cad5', '#d5d7e0', '#e1e2e7', '#d3d5de', '#3760bf', '#2e7de9'] }
] as const;

export const DARK_THEMES = [
	{ id: 'default', name: 'Default', swatch: ['#050506', '#1c1c1e', '#0f0f11', '#232326', '#f2f2f7', '#7983f5'] },
	{ id: 'oled', name: 'OLED', swatch: ['#000000', '#000000', '#000000', '#141416', '#f4f4f5', '#7c88e8'] },
	{ id: 'tokyo', name: 'Tokyo Night', swatch: ['#121219', '#16161e', '#1a1b26', '#24283b', '#c0caf5', '#7aa2f7'] }
] as const;

/** Accent colours. `theme` keeps the theme's own (Tokyo Night's blue, for one). */
export const ACCENTS = [
	{ id: '#5865f2', name: 'Blurple' },
	{ id: '#0a84ff', name: 'Blue' },
	{ id: '#30b0c7', name: 'Teal' },
	{ id: '#34c759', name: 'Green' },
	{ id: '#ff9f0a', name: 'Orange' },
	{ id: '#ff3b30', name: 'Red' },
	{ id: '#ff375f', name: 'Pink' },
	{ id: '#af52de', name: 'Purple' },
	{ id: '#8e8e93', name: 'Graphite' }
] as const;
export const DEFAULT_ACCENT = '#5865f2';

/** Black or white, whichever reads better on the colour. */
function onColor(hex: string) {
	const n = parseInt(hex.slice(1), 16);
	const lin = (c: number) => ((c /= 255) <= 0.03928 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4);
	const L = 0.2126 * lin(n >> 16) + 0.7152 * lin((n >> 8) & 255) + 0.0722 * lin(n & 255);
	// White unless it falls short of 4.5:1.
	return 1.05 / (L + 0.05) >= 4.5 ? '#ffffff' : '#0b0b0c';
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
	setLight(id: string) {
		this.light = id;
		write('theme.light', id);
		const r = document.documentElement;
		if (id === 'default') delete r.dataset.light;
		else r.dataset.light = id;
		report();
	}
	setDark(id: string) {
		this.dark = id;
		write('theme.dark', id);
		const r = document.documentElement;
		if (id === 'default') delete r.dataset.dark;
		else r.dataset.dark = id;
		report();
	}
}

export const theme = new Theme();
