// Keyboard shortcuts: one table, so the keys can be listed and changed in Settings → Keyboard.
// A chord is written like `mod+k` or `alt+shift+arrowdown`: `mod` is ⌘ on a Mac and Ctrl
// elsewhere. Changes are kept on this device, as the other preferences are.

export type ShortcutId =
	| 'search'
	| 'previousChat'
	| 'nextChat'
	| 'previousUnread'
	| 'nextUnread'
	| 'back'
	| 'forward'
	| 'markRead'
	| 'selectMessages'
	| 'reply'
	| 'edit'
	| 'forwardMessage'
	| 'react';

export interface Shortcut {
	label: string;
	group: 'Moving around' | 'In a chat' | 'A selected message';
	keys: string;
}

export const SHORTCUTS: Record<ShortcutId, Shortcut> = {
	search: { label: 'Search chats', group: 'Moving around', keys: 'mod+k' },
	previousChat: { label: 'Previous chat in the list', group: 'Moving around', keys: 'alt+arrowup' },
	nextChat: { label: 'Next chat in the list', group: 'Moving around', keys: 'alt+arrowdown' },
	previousUnread: { label: 'Previous unread chat', group: 'Moving around', keys: 'alt+shift+arrowup' },
	nextUnread: { label: 'Next unread chat', group: 'Moving around', keys: 'alt+shift+arrowdown' },
	back: { label: 'Back to the chat you were in', group: 'Moving around', keys: 'mod+[' },
	forward: { label: 'Forward again', group: 'Moving around', keys: 'mod+]' },
	markRead: { label: 'Mark the chat read', group: 'In a chat', keys: 'escape' },
	selectMessages: { label: 'Select messages with the keyboard', group: 'In a chat', keys: 'shift+tab' },
	reply: { label: 'Reply', group: 'A selected message', keys: 'r' },
	edit: { label: 'Edit', group: 'A selected message', keys: 'e' },
	forwardMessage: { label: 'Forward', group: 'A selected message', keys: 'f' },
	react: { label: 'React', group: 'A selected message', keys: '+' }
};

/** Keys that do one thing and can't be changed, listed in Settings beside the others. */
export const FIXED: { group: string; label: string; keys: string[] }[] = [
	{ group: 'In a chat', label: 'Send', keys: ['enter'] },
	{ group: 'In a chat', label: 'New line', keys: ['shift+enter'] },
	{ group: 'In a chat', label: 'Edit your last message', keys: ['arrowup'] },
	{ group: 'In a chat', label: 'Stop replying or editing', keys: ['escape'] },
	{ group: 'In a chat', label: 'Accept a suggestion', keys: ['tab', 'enter'] },
	{ group: 'In a chat', label: 'Start typing anywhere to write', keys: [] },
	{ group: 'A selected message', label: 'Select the one above or below', keys: ['arrowup', 'arrowdown'] },
	{ group: 'A selected message', label: 'Back to writing', keys: ['escape'] },
	{ group: 'Photos', label: 'Zoom in and out', keys: ['+', '-'] },
	{ group: 'Photos', label: 'Fit to the window', keys: ['0'] },
	{ group: 'Photos', label: 'Close', keys: ['escape'] }
];

export const isMac = typeof navigator !== 'undefined' && /Mac|iPhone|iPad/.test(navigator.platform || navigator.userAgent);

const KEY_NAMES: Record<string, string> = { ' ': 'space', esc: 'escape', del: 'delete', '=': '=', plus: '+' };

/** The chord a key press makes, in the table's spelling. */
export function chordOf(e: KeyboardEvent): string {
	let key = e.key.toLowerCase();
	key = KEY_NAMES[key] ?? key;
	const mods: string[] = [];
	if (isMac ? e.metaKey : e.ctrlKey) mods.push('mod');
	if (isMac && e.ctrlKey) mods.push('ctrl');
	if (e.altKey) mods.push('alt');
	// Shift is part of a letter or a named key (shift+tab), not of a symbol it typed (+ is shift+=).
	if (e.shiftKey && (key.length > 1 || /[a-z0-9]/.test(key))) mods.push('shift');
	return [...mods, key].join('+');
}

const isModifier = (key: string) => ['meta', 'control', 'alt', 'shift', 'os', 'capslock', 'fn'].includes(key.toLowerCase());

/** A key press that can be a shortcut (not a modifier on its own). */
export const isChord = (e: KeyboardEvent) => !isModifier(e.key);

function load(): Partial<Record<ShortcutId, string>> {
	try {
		return JSON.parse(localStorage.getItem('shortcuts') ?? '{}');
	} catch {
		return {};
	}
}

class Shortcuts {
	custom = $state<Partial<Record<ShortcutId, string>>>(load());

	keys(id: ShortcutId): string {
		return this.custom[id] ?? SHORTCUTS[id].keys;
	}
	matches(id: ShortcutId, e: KeyboardEvent): boolean {
		const keys = this.keys(id);
		return !!keys && chordOf(e) === keys;
	}
	/** Another shortcut already on this chord, where they'd both be live at once. */
	clash(id: ShortcutId, chord: string): ShortcutId | undefined {
		const selected = SHORTCUTS[id].group === 'A selected message';
		return (Object.keys(SHORTCUTS) as ShortcutId[]).find(
			(other) => other !== id && this.keys(other) === chord && (SHORTCUTS[other].group === 'A selected message') === selected
		);
	}
	set(id: ShortcutId, chord: string) {
		const next = { ...this.custom };
		if (chord === SHORTCUTS[id].keys) delete next[id];
		else next[id] = chord;
		this.custom = next;
		this.save();
	}
	reset(id?: ShortcutId) {
		if (id) {
			const next = { ...this.custom };
			delete next[id];
			this.custom = next;
		} else this.custom = {};
		this.save();
	}
	private save() {
		try {
			localStorage.setItem('shortcuts', JSON.stringify(this.custom));
		} catch {}
	}
}

export const shortcuts = new Shortcuts();

const MAC: Record<string, string> = { mod: '⌘', ctrl: '⌃', alt: '⌥', shift: '⇧' };
const OTHER: Record<string, string> = { mod: 'Ctrl', ctrl: 'Ctrl', alt: 'Alt', shift: 'Shift' };
const NAMES: Record<string, string> = {
	arrowup: '↑',
	arrowdown: '↓',
	arrowleft: '←',
	arrowright: '→',
	escape: 'Esc',
	enter: isMac ? '↩' : 'Enter',
	tab: 'Tab',
	space: 'Space',
	backspace: isMac ? '⌫' : 'Backspace',
	delete: 'Del'
};

/** A chord as keycaps: `mod+k` is ⌘ and K on a Mac, Ctrl and K elsewhere. */
export function keycaps(chord: string): string[] {
	if (!chord) return [];
	const parts = chord.split('+');
	// `+` itself splits into empty parts.
	const key = chord.endsWith('++') || chord === '+' ? '+' : parts.at(-1)!;
	const mods = chord === '+' ? [] : parts.slice(0, chord.endsWith('++') ? -2 : -1);
	const names = isMac ? MAC : OTHER;
	return [...mods.map((m) => names[m] ?? m), NAMES[key] ?? (key.length === 1 ? key.toUpperCase() : key[0].toUpperCase() + key.slice(1))];
}
