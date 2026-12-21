// Toasts and confirmation prompts: state here, drawn by Toast.svelte and Confirm.svelte.

interface ToastItem {
	id: number;
	text: string;
	tone: 'default' | 'danger';
	undo?: () => void;
}
let next = 0;
export const toasts = $state<{ items: ToastItem[] }>({ items: [] });

/** Show a short confirmation (or error) at the bottom of the screen, optionally with Undo. */
export function toast(text: string, tone: ToastItem['tone'] = 'default', undo?: () => void) {
	const id = next++;
	toasts.items = [...toasts.items, { id, text, tone, undo }];
	// Long enough to read: an error, or a chance to undo, stays longer.
	setTimeout(() => dismissToast(id), undo ? 6000 : tone === 'danger' ? 4500 : 2600);
}
export function dismissToast(id: number) {
	toasts.items = toasts.items.filter((t) => t.id !== id);
}

interface Ask {
	title: string;
	body?: string;
	/** The button's label: the action, e.g. "Leave". */
	action: string;
	danger?: boolean;
	resolve: (ok: boolean) => void;
}
export const asking = $state<{ ask?: Ask }>({});

/** Ask before doing something that can't be undone. Resolves true to go ahead. */
export function confirmAction(opts: Omit<Ask, 'resolve'>): Promise<boolean> {
	asking.ask?.resolve(false);
	return new Promise((resolve) => { asking.ask = { danger: true, ...opts, resolve }; });
}

export function clearFeedback() {
	asking.ask?.resolve(false);
	asking.ask = undefined;
	toasts.items = [];
}
