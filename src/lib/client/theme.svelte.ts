// Appearance: the mode (system, light or dark) and which theme each mode uses.

import { reportTheme } from './native.ts';

/** Tell the iOS app once the new colours are on screen. */
const report = () => requestAnimationFrame(reportTheme);

export type Mode = 'system' | 'light' | 'dark';

/** Swatches for the settings previews: rail, sidebar, main, raised, text, accent. */
export const LIGHT_THEMES = [
	{ id: 'default', name: 'Default', swatch: ['#ebebee', '#f6f6f7', '#ffffff', '#f2f2f4', '#27272a', '#4f5bd5'] },
	{ id: 'tokyo', name: 'Tokyo Night Day', swatch: ['#c8cad5', '#d5d7e0', '#e1e2e7', '#d3d5de', '#3760bf', '#2e7de9'] }
] as const;

export const DARK_THEMES = [
	{ id: 'default', name: 'Default', swatch: ['#0e0e10', '#141416', '#18181b', '#1e1e21', '#f4f4f5', '#7c88e8'] },
	{ id: 'oled', name: 'OLED', swatch: ['#000000', '#000000', '#000000', '#141416', '#f4f4f5', '#7c88e8'] },
	{ id: 'tokyo', name: 'Tokyo Night', swatch: ['#121219', '#16161e', '#1a1b26', '#24283b', '#c0caf5', '#7aa2f7'] }
] as const;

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
