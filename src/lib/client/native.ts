// The iOS app's side of the page: `window.native`, defined by the app before any of our scripts
// run (ios/Chat/WebController.swift). Undefined in a browser, where everything here is a no-op.

type Haptic = 'light' | 'medium' | 'rigid' | 'selection' | 'success' | 'warning' | 'error';

interface Native {
	platform: 'ios';
	keyboardHeight: number;
	post(message: { kind: string; [k: string]: unknown }): Promise<unknown>;
	on(event: string, fn: (detail: any) => void): () => void;
}

export const native: Native | undefined = (globalThis as { native?: Native }).native;

/** A touch screen: gestures and sheets rather than hover toolbars and popovers. */
export const touch = typeof matchMedia === 'function' && matchMedia('(pointer: coarse)').matches;

/** A phone-sized screen, where the room list and a conversation are one stack. */
export const narrow = () => typeof matchMedia === 'function' && matchMedia('(max-width: 767px)').matches;

export function haptic(style: Haptic = 'light') {
	void native?.post({ kind: 'haptic', style }).catch(() => {});
}

/** The page's background and mode, for the app's window (status bar, keyboard, overscroll). */
export function reportTheme() {
	if (!native) return;
	const bg = getComputedStyle(document.body).backgroundColor;
	// Resolve whatever colour syntax the theme uses (oklch) to sRGB bytes.
	const c = document.createElement('canvas');
	c.width = c.height = 1;
	const g = c.getContext('2d');
	let background: string | undefined;
	if (g) {
		g.fillStyle = bg;
		g.fillRect(0, 0, 1, 1);
		const [r, gr, b] = g.getImageData(0, 0, 1, 1).data;
		background = `rgb(${r}, ${gr}, ${b})`;
	}
	// The chosen mode, not the resolved one: in system mode the window must keep following iOS.
	const scheme = document.documentElement.dataset.theme ?? 'system';
	void native.post({ kind: 'theme', scheme, background }).catch(() => {});
}

let readySent = false;
/** The app has something worth showing: the launch screen gives way to it. */
export function ready() {
	if (readySent || !native) return;
	readySent = true;
	performance.mark('ready');
	reportTheme();
	requestAnimationFrame(() => void native!.post({ kind: 'ready' }).catch(() => {}));
}
