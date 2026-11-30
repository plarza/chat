// Appearance: the mode (system, light or dark) and which theme each mode uses.

import { reportTheme } from './native.ts';

/** Tell the iOS app once the new colours are on screen. */
const report = () => requestAnimationFrame(reportTheme);

export type Mode = 'system' | 'light' | 'dark';

/** Swatches for the settings previews: rail, sidebar, main, raised, text, accent. */
export const LIGHT_THEMES = [
	{ id: 'default', name: 'Default', swatch: ['#ffffff', '#ffffff', '#ffffff', '#f1f1f4', '#1d1d1f', '#1d1d1f'] },
	{ id: 'dawn', name: 'Rosé Pine Dawn', swatch: ['#faf4ed', '#faf4ed', '#faf4ed', '#f2e9e1', '#575279', '#ab5e74'] },
	{ id: 'everforest', name: 'Everforest', swatch: ['#fdf6e3', '#fdf6e3', '#fdf6e3', '#efebd4', '#5c6a72', '#287f5e'] },
	{ id: 'ayu', name: 'Ayu Light', swatch: ['#fcfcfc', '#fcfcfc', '#fcfcfc', '#eef0f2', '#5c6166', '#cd7433'] },
	{ id: 'gruvbox', name: 'Gruvbox Light', swatch: ['#fbf1c7', '#fbf1c7', '#fbf1c7', '#f2e5bc', '#654735', '#ae5409'] },
	{ id: 'one', name: 'One Light', swatch: ['#fafafa', '#fafafa', '#fafafa', '#ececed', '#383a42', '#3c71e3'] }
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
/**
 * Each theme's own colours, in the same thirteen places (eleven hues, a dark and a light neutral):
 * the accent, name colour and bubble pickers offer the current theme's, and a pick is kept as
 * its place ('p:red'), so another theme shows its own red.
 */
const SLOTS = ['red', 'orange', 'yellow', 'green', 'mint', 'teal', 'blue', 'indigo', 'purple', 'pink', 'brown', 'ink', 'paper'] as const;
const NAMES: Record<(typeof SLOTS)[number], string> = { red: 'Red', orange: 'Orange', yellow: 'Yellow', green: 'Green', mint: 'Mint', teal: 'Teal', blue: 'Blue', indigo: 'Indigo', purple: 'Purple', pink: 'Pink', brown: 'Brown', ink: 'Dark', paper: 'Light' };
export type Swatch = { id: string; name: string; hex: string };
const pal = (hexes: string[]): Swatch[] => SLOTS.map((id, i) => ({ id, name: NAMES[id], hex: hexes[i] }));
const DEFAULT_DARK = pal(['#ff453a', '#ff9f0a', '#ffd60a', '#30d158', '#63e6e2', '#40c8e0', '#0a84ff', '#7983f5', '#bf5af2', '#ff375f', '#ac8e68', '#3a3a3c', '#e5e5ea']);
const PALETTES: Record<string, Swatch[]> = {
	'light:default': pal(['#ff3b30', '#ff9500', '#ffcc00', '#34c759', '#00c7be', '#30b0c7', '#0a84ff', '#5865f2', '#af52de', '#ff2d55', '#a2845e', '#2c2c2e', '#d1d1d6']),
	'light:dawn': pal(['#b4637a', '#d7827e', '#ea9d34', '#6d8f6b', '#56949f', '#286983', '#4a6fa5', '#907aa9', '#9a6ba8', '#d0879b', '#a07e6a', '#575279', '#dfdad9']),
	'light:everforest': pal(['#f85552', '#f57d26', '#dfa000', '#8da101', '#35a77c', '#3a9a8f', '#3a94c5', '#6b7fc4', '#df69ba', '#e66868', '#a8865f', '#5c6a72', '#e0dcc7']),
	'light:ayu': pal(['#f07171', '#fa8d3e', '#f2ae49', '#86b300', '#4cbf99', '#55b4d4', '#399ee6', '#6c7fd8', '#a37acc', '#ef7a9a', '#b08a62', '#5c6166', '#e1e4e8']),
	'light:gruvbox': pal(['#c14a4a', '#c35e0a', '#b47109', '#6c782e', '#4c7a5d', '#45707a', '#3f6f8f', '#5f6ca0', '#945e80', '#b85a72', '#8f6a4a', '#654735', '#e5d5ad']),
	'light:one': pal(['#e45649', '#e07a2f', '#c18401', '#50a14f', '#3fa89b', '#0184bc', '#4078f2', '#5c6bd8', '#a626a4', '#d5508f', '#9a7652', '#383a42', '#e5e5e6']),
	'dark:default': DEFAULT_DARK,
	'dark:oled': DEFAULT_DARK,
	'dark:rosepine': pal(['#eb6f92', '#eb9a7a', '#f6c177', '#95c7a0', '#9ccfd8', '#5fa8b8', '#88a6e0', '#a5a0f0', '#c4a7e7', '#ebbcba', '#b8987e', '#524f67', '#e0def4']),
	'dark:kanagawa': pal(['#e46876', '#ffa066', '#e6c384', '#98bb6c', '#7aa89f', '#6a9589', '#7e9cd8', '#7f8fd0', '#957fb8', '#d27e99', '#a68a64', '#54546d', '#dcd7ba']),
	'dark:gruvbox': pal(['#ea6962', '#e78a4e', '#d8a657', '#a9b665', '#89b482', '#6fa89a', '#7daea3', '#8a95c9', '#d3869b', '#e0849a', '#b8956a', '#5a524c', '#d4be98']),
	'dark:nord': pal(['#bf616a', '#d08770', '#ebcb8b', '#a3be8c', '#8fbcbb', '#88c0d0', '#81a1c1', '#5e81ac', '#b48ead', '#c9869b', '#a58a6f', '#4c566a', '#e5e9f0'])
};
/** Halfway between a palette's dark and light neutrals. */
function grey(p: Swatch[]) {
	const [a, b] = ['ink', 'paper'].map((id) => parseInt(p.find((c) => c.id === id)!.hex.slice(1), 16));
	const mid = (sh: number) => Math.round((((a >> sh) & 255) + ((b >> sh) & 255)) / 2);
	return '#' + [16, 8, 0].map((sh) => mid(sh).toString(16).padStart(2, '0')).join('');
}
/** Until you pick one, the accent is the theme's own (the default theme's is blurple). */
const DEFAULT_ACCENT = 'theme';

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

/**
 * The accent on screen: a theme palette colour as it is (each theme's are made for its mode), a
 * custom one lifted for dark mode, or none for the theme's own. app.html applies the last one
 * before the app loads, so there's no flash.
 */
function applyAccent(accent: string, resolved?: string) {
	const s = document.documentElement.style;
	if (accent.startsWith('p:') && resolved) {
		s.setProperty('--user-accent', resolved);
		s.setProperty('--user-accent-fg', onColor(resolved, 3));
		write('theme.accent.resolved', resolved);
		return;
	}
	write('theme.accent.resolved', '');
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
	/** The system's dark mode, for 'system'. */
	systemDark = $state(typeof matchMedia === 'function' && matchMedia('(prefers-color-scheme: dark)').matches);

	constructor() {
		if (typeof matchMedia === 'function') matchMedia('(prefers-color-scheme: dark)').addEventListener('change', (e) => (this.systemDark = e.matches));
	}

	/** The mode on screen. */
	get isDark() {
		return this.mode === 'dark' || (this.mode === 'system' && this.systemDark);
	}
	/** The colours on offer: the theme on screen's own. */
	get palette(): Swatch[] {
		return this.isDark ? (PALETTES[`dark:${this.dark}`] ?? DEFAULT_DARK) : (PALETTES[`light:${this.light}`] ?? PALETTES['light:default']);
	}
	/**
	 * The colours a picker offers: the eleven hues and a grey halfway between the theme's two
	 * neutrals (which only repeat the text and background colours a Default swatch already gives).
	 */
	get choices(): Swatch[] {
		const p = this.palette;
		return [...p.filter((c) => c.id !== 'ink' && c.id !== 'paper'), { id: 'grey', name: 'Grey', hex: grey(p) }];
	}
	/** A stored colour ('p:red' or '#rrggbb') as a colour here. */
	resolve(v: string | undefined): string | undefined {
		if (!v) return undefined;
		if (v === 'p:grey') return grey(this.palette);
		if (v.startsWith('p:')) return this.palette.find((p) => p.id === v.slice(2))?.hex;
		return /^#[0-9a-f]{6}$/i.test(v) ? v : undefined;
	}

	setAccent(accent: string) {
		this.accent = accent;
		write('theme.accent', accent);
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

// The accent follows the theme on screen: a palette pick is that theme's colour.
if (typeof document !== 'undefined')
	$effect.root(() => {
		$effect(() => applyAccent(theme.accent, theme.resolve(theme.accent)));
		// The browser's own bar (Safari's tab bar, a home-screen app's status bar) in the
		// sidebar's colour, whichever theme is on screen.
		$effect(() => {
			void [theme.isDark, theme.light, theme.dark, theme.mode];
			requestAnimationFrame(syncThemeColor);
		});
		matchMedia('(prefers-color-scheme: dark)').addEventListener('change', () => requestAnimationFrame(syncThemeColor));
	});

function syncThemeColor() {
	const probe = document.createElement('div');
	probe.style.cssText = 'position:absolute;width:0;height:0;background:var(--color-sidebar)';
	document.body.append(probe);
	const colour = getComputedStyle(probe).backgroundColor;
	probe.remove();
	let meta = document.querySelector<HTMLMetaElement>('meta[name="theme-color"]');
	if (!meta) {
		meta = document.createElement('meta');
		meta.name = 'theme-color';
		document.head.append(meta);
	}
	meta.content = colour;
}
