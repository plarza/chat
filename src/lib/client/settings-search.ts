// Searching your settings: every page, and every setting on one, by the words people use for it.
// A query matches a setting when each word in it does: as a word in its name, its page or section,
// or one of the other words it goes by ("dark mode" finds Mode, "block" finds Ignored), allowing a
// typo. The best matches come first: a name that starts with what you typed, before a word buried
// in a synonym.

import { crypto, type AccountSettingsTab } from './state.svelte.ts';
import { layout, prefs, SOUNDS } from './prefs.svelte.ts';
import { theme, type Mode } from './theme.svelte.ts';
import { keycaps, SHORTCUTS, shortcuts, type ShortcutId } from './shortcuts.svelte.ts';
import { touch } from './device.ts';
import { signOut } from './actions.ts';

export interface SettingEntry {
	id: string;
	label: string;
	page: AccountSettingsTab;
	/** The heading it's under on its page. */
	section?: string;
	/** Other words for it. */
	words?: string;
	icon?: string;
	/** Where it is on its page: a row or heading whose text starts so, or a selector. */
	anchor?: string | string[];
	selector?: string;
	/** What it's set to, on the right. */
	value?: () => string | undefined;
	warn?: () => boolean;
	/** Flipped in place, from the result. */
	toggle?: { get: () => boolean; set: (on: boolean) => void };
	/** One of a few, picked in place, from the result. */
	choices?: { options: readonly (readonly [string, string])[]; get: () => string; set: (v: string) => void };
	/** Done rather than shown. */
	run?: () => void;
	danger?: boolean;
}

export const PAGES: Record<Exclude<AccountSettingsTab, 'home'>, { label: string; icon: string; words: string }> = {
	account: { label: 'Account', icon: 'icon-[lucide--user-round]', words: 'profile me myself edit profile' },
	notifications: { label: 'Notifications', icon: 'icon-[lucide--bell]', words: 'alerts notify push pings badges' },
	appearance: { label: 'Appearance', icon: 'icon-[lucide--palette]', words: 'look display theme colours colors style design' },
	emoji: { label: 'Emoji', icon: 'icon-[lucide--smile]', words: 'emojis emotes stickers reactions custom' },
	security: { label: 'Security', icon: 'icon-[lucide--shield-check]', words: 'privacy encryption e2ee keys safety secure' },
	sessions: { label: 'Sessions', icon: 'icon-[lucide--monitor-smartphone]', words: 'devices logins signed in computers phones' },
	keyboard: { label: 'Keyboard', icon: 'icon-[lucide--keyboard]', words: 'shortcuts hotkeys keybindings keys' }
};

const MODES: readonly (readonly [Mode, string])[] = [
	['system', 'System'],
	['light', 'Light'],
	['dark', 'Dark']
];

const status = () => {
	const c = crypto.value;
	return c.verification === 'verified' ? 'Verified' : c.verification === 'unverified' ? 'Not verified' : undefined;
};
const backup = () => ({ enabled: 'On', incomplete: 'Key needed', disabled: 'Off' })[crypto.value.recovery as string];

const SETTINGS: SettingEntry[] = [
	// Account
	{ id: 'name', label: 'Display name', page: 'account', words: 'name nickname username rename call me', selector: '.who' },
	{ id: 'avatar', label: 'Profile picture', page: 'account', words: 'avatar photo pfp image picture face', selector: '.me' },
	{ id: 'banner', label: 'Banner', page: 'account', words: 'header cover background image', selector: '.hero, .soft-pill' },
	{ id: 'name-colour', label: 'Name colour', page: 'account', words: 'color username colour name color', anchor: 'Name colour' },
	{ id: 'user-id', label: 'Your ID', page: 'account', words: 'matrix id mxid handle user id username address copy', selector: '.handle' },
	{ id: 'server', label: 'Server', page: 'account', section: 'Signed in', words: 'homeserver host', anchor: 'Server' },
	{ id: 'device-id', label: 'Device ID', page: 'account', section: 'Signed in', words: 'device id this device', anchor: 'Device' },
	{ id: 'manage-account', label: 'Manage account', page: 'account', section: 'Signed in', words: 'password change password email delete account deactivate', anchor: 'Manage account' },

	// Notifications
	{ id: 'groups', label: 'Group notifications', page: 'notifications', section: 'By default', words: 'groups rooms channels', anchor: 'Groups' },
	{ id: 'dms', label: 'DM notifications', page: 'notifications', section: 'By default', words: 'direct messages dms private', anchor: 'DMs' },
	{ id: 'mentions', label: 'Mentions of me', page: 'notifications', section: 'Notify me about', words: 'mentions @ pings tagged name', anchor: 'Mentions of me' },
	{ id: 'room-mention', label: '@room', page: 'notifications', section: 'Notify me about', words: 'everyone @everyone here room mention', anchor: '@room' },
	{ id: 'invites', label: 'Invites', page: 'notifications', section: 'Notify me about', words: 'invitations invited', anchor: 'Invites' },
	{ id: 'calls', label: 'Calls', page: 'notifications', section: 'Notify me about', words: 'ringing ring phone call', anchor: 'Calls' },
	{ id: 'keywords', label: 'Keywords', page: 'notifications', words: 'words highlight triggers alert words', anchor: 'Keywords' },
	{
		id: 'desktop',
		label: touch ? 'Notifications on this device' : 'Desktop notifications',
		page: 'notifications',
		section: 'This device',
		words: 'push banners browser permission allow popups',
		anchor: ['Desktop notifications', 'Notifications']
	},
	{
		id: 'sound',
		label: 'Notification sound',
		page: 'notifications',
		section: 'This device',
		words: 'sound ding chime tone audio ringtone ping',
		anchor: 'Sound',
		value: () => SOUNDS.find((s) => s.id === prefs.sound)?.name
	},

	// Appearance
	{
		id: 'mode',
		label: 'Mode',
		page: 'appearance',
		words: 'dark mode light mode night theme system appearance',
		anchor: 'Mode',
		choices: { options: MODES, get: () => theme.mode, set: (v) => theme.setMode(v as Mode) }
	},
	{
		id: 'layout',
		label: 'Messages as bubbles or rows',
		page: 'appearance',
		words: 'layout bubbles rows compact density message style irc',
		anchor: 'Messages',
		choices: {
			options: [
				['bubbles', 'Bubbles'],
				['rows', 'Rows']
			],
			get: () => (layout.bubbles ? 'bubbles' : 'rows'),
			set: (v) => prefs.set('messageLayout', v as 'bubbles' | 'rows')
		}
	},
	{ id: 'accent', label: 'Accent colour', page: 'appearance', words: 'accent color tint highlight brand', anchor: 'Accent' },
	{ id: 'bubble-mine', label: 'Your bubbles', page: 'appearance', words: 'bubble colour color my messages', anchor: 'Your bubbles' },
	{ id: 'bubble-theirs', label: 'Everyone else’s bubbles', page: 'appearance', words: 'bubble colour color their messages others', anchor: 'Everyone else’s' },
	{ id: 'light-theme', label: 'Light theme', page: 'appearance', words: 'themes palette colours colors light', anchor: 'Light' },
	{ id: 'dark-theme', label: 'Dark theme', page: 'appearance', words: 'themes palette colours colors dark night', anchor: 'Dark' },
	{
		id: 'show-deleted',
		label: 'Show deleted messages',
		page: 'appearance',
		words: 'deleted removed redacted hide',
		anchor: 'Show deleted messages',
		toggle: { get: () => prefs.showDeleted, set: (on) => prefs.set('showDeleted', on) }
	},
	{
		id: 'show-updates',
		label: 'Show chat updates',
		page: 'appearance',
		words: 'joins leaves joined left membership events changes hide',
		anchor: 'Show chat updates',
		toggle: { get: () => prefs.showUpdates, set: (on) => prefs.set('showUpdates', on) }
	},

	// Emoji
	{ id: 'reactions', label: 'Quick reactions', page: 'emoji', words: 'reactions double tap favourite emoji react', anchor: 'Reactions' },
	{ id: 'your-emoji', label: 'Your emoji', page: 'emoji', words: 'custom emoji emotes stickers pack upload', anchor: 'Your emoji' },
	{ id: 'room-emoji', label: 'Emoji from rooms', page: 'emoji', words: 'packs everywhere room emotes', anchor: 'From rooms, in every room' },

	// Security
	{ id: 'verify', label: 'Verify this device', page: 'security', section: 'This device', words: 'verification verified trust cross-signing emoji qr code', anchor: 'Verification', value: status, warn: () => crypto.value.verification === 'unverified' },
	{ id: 'backup', label: 'Key backup', page: 'security', section: 'Recovery', words: 'backup secure backup history old messages', anchor: 'Key backup', value: backup, warn: () => crypto.value.recovery === 'incomplete' },
	{ id: 'recovery-key', label: 'Recovery key', page: 'security', section: 'Recovery', words: 'security key passphrase restore new key lost', anchor: 'Key backup' },
	{ id: 'read-receipts', label: 'Send read receipts', page: 'security', section: 'Privacy', words: 'read receipts seen ticks blue ticks', anchor: 'Send read receipts' },
	{ id: 'typing', label: 'Show when you’re typing', page: 'security', section: 'Privacy', words: 'typing indicator', anchor: 'Show when you’re typing' },
	{ id: 'online', label: 'Show when you’re online', page: 'security', section: 'Privacy', words: 'online presence status last seen invisible away active', anchor: 'Show when you’re online' },
	{
		id: 'link-previews',
		label: 'Link previews',
		page: 'security',
		section: 'Privacy',
		words: 'url previews embeds unfurl links',
		anchor: 'Link previews',
		toggle: { get: () => prefs.linkPreviews, set: (on) => prefs.set('linkPreviews', on) }
	},
	{
		id: 'link-previews-encrypted',
		label: 'Link previews in encrypted chats',
		page: 'security',
		section: 'Privacy',
		words: 'url previews embeds encrypted e2ee',
		anchor: 'In encrypted chats',
		toggle: { get: () => prefs.linkPreviewsEncrypted, set: (on) => prefs.set('linkPreviewsEncrypted', on) }
	},
	{ id: 'ignored', label: 'Ignored people', page: 'security', words: 'ignore ignored block blocked unblock unignore', anchor: 'Ignored' },
	{ id: 'reset-identity', label: 'Reset identity', page: 'security', section: 'Identity', words: 'reset keys lost encryption start over', anchor: 'Reset identity', danger: true },

	// Sessions
	{ id: 'sessions', label: 'Signed-in sessions', page: 'sessions', words: 'devices logged in where signed in sign out other devices rename', anchor: ['This session', 'Other sessions'] },

	{ id: 'sign-out', label: 'Sign out', page: 'home', words: 'log out logout sign off leave exit', icon: 'icon-[lucide--log-out]', run: () => void signOut(), danger: true }
];

/** Every setting there is to find, with the pages themselves and each keyboard shortcut. */
function settingsIndex(): SettingEntry[] {
	const pages = (Object.keys(PAGES) as (keyof typeof PAGES)[])
		.filter((p) => !(touch && p === 'keyboard'))
		.map((p): SettingEntry => ({ id: `page-${p}`, label: PAGES[p].label, page: p, words: PAGES[p].words }));
	const keys = touch
		? []
		: (Object.keys(SHORTCUTS) as ShortcutId[]).map(
				(id): SettingEntry => ({
					id: `key-${id}`,
					label: SHORTCUTS[id].label,
					page: 'keyboard',
					section: SHORTCUTS[id].group,
					words: 'shortcut keyboard key hotkey',
					anchor: SHORTCUTS[id].label,
					value: () => keycaps(shortcuts.keys(id) ?? '').join(' ')
				})
			);
	return [...pages, ...SETTINGS, ...keys];
}

// ---------------------------------------------------------------------------------------------
// Matching
// ---------------------------------------------------------------------------------------------

/** Words that say what to do with a setting, not which one. */
const FILLER = new Set(
	'a an the my me i to of for how do can where is are what want wanna change set setting settings turn on off enable disable toggle switch make get see find adjust edit update please'.split(' ')
);

const fold = (s: string) =>
	s
		.normalize('NFKD')
		.replace(/[̀-ͯ]/g, '')
		.replace(/[’‘]/g, "'")
		.toLowerCase();
const words = (s: string) => fold(s).split(/[^a-z0-9@']+/).filter(Boolean);

/** Edits between two short words, up to `max` (more is `max + 1`). */
function distance(a: string, b: string, max: number) {
	if (Math.abs(a.length - b.length) > max) return max + 1;
	let prev = Array.from({ length: b.length + 1 }, (_, i) => i);
	let prev2: number[] = [];
	for (let i = 1; i <= a.length; i++) {
		const row = [i];
		let best = i;
		for (let j = 1; j <= b.length; j++) {
			let d = Math.min(prev[j] + 1, row[j - 1] + 1, prev[j - 1] + (a[i - 1] === b[j - 1] ? 0 : 1));
			// Two letters swapped is one slip.
			if (i > 1 && j > 1 && a[i - 1] === b[j - 2] && a[i - 2] === b[j - 1]) d = Math.min(d, prev2[j - 2] + 1);
			row.push(d);
			best = Math.min(best, d);
		}
		if (best > max) return max + 1;
		prev2 = prev;
		prev = row;
	}
	return prev[b.length];
}

/** How well one typed word fits a field's words: 1 for the same word, less for a start or a slip. */
function fit(token: string, field: string[]): number {
	let best = 0;
	for (const w of field) {
		if (w === token) return 1;
		if (w.startsWith(token)) best = Math.max(best, 0.6 + 0.3 * (token.length / w.length));
		else if (token.length >= 3 && w.includes(token)) best = Math.max(best, 0.4);
		else if (token.length >= 4) {
			const max = token.length >= 7 ? 2 : 1;
			// A slip in the word, or in the start of a longer one.
			const d = Math.min(distance(token, w, max), w.length > token.length ? distance(token, w.slice(0, token.length), max) : max + 1);
			if (d <= max) best = Math.max(best, 0.45 - 0.1 * (d - 1));
		}
	}
	return best;
}

export interface Hit {
	entry: SettingEntry;
	score: number;
	/** Where the name matched, as [start, end) ranges, to mark. */
	marks: [number, number][];
}

export function searchSettings(query: string, index: SettingEntry[] = settingsIndex()): Hit[] {
	const q = fold(query).trim();
	if (!q) return [];
	let tokens = words(q);
	const meant = tokens.filter((t) => !FILLER.has(t));
	if (meant.length) tokens = meant;
	if (!tokens.length) return [];
	const hits: Hit[] = [];
	for (const entry of index) {
		const page = entry.page === 'home' ? [] : words(PAGES[entry.page].label);
		const fields: [string[], number][] = [
			[words(entry.label), 10],
			[words(entry.words ?? ''), 6],
			[words(entry.section ?? ''), 3],
			[page, 2.5]
		];
		// Every word should match. In a longer query one may not ("block someone"), at a cost, as
		// long as another matched as itself rather than as a typo.
		let score = 0;
		let missed = 0;
		let sure = false;
		for (const t of tokens) {
			let best = 0;
			for (const [f, weight] of fields) {
				const how = fit(t, f);
				best = Math.max(best, how * weight);
				if (how >= 0.6) sure = true;
			}
			if (!best) missed++;
			score += best;
		}
		if (missed && (tokens.length < 2 || missed > tokens.length / 2 || !sure)) continue;
		score -= missed * 4;
		const label = fold(entry.label);
		if (label === q) score += 20;
		else if (label.startsWith(q)) score += 10;
		score -= entry.label.length / 100;
		hits.push({ entry, score, marks: marksIn(entry.label, tokens) });
	}
	return hits.sort((a, b) => b.score - a.score);
}

/** Where each typed word starts a word of the name. */
function marksIn(label: string, tokens: string[]): [number, number][] {
	const folded = fold(label);
	const out: [number, number][] = [];
	const re = /[a-z0-9@']+/g;
	for (let m = re.exec(folded); m; m = re.exec(folded)) {
		const t = tokens.filter((t) => m![0].startsWith(t)).sort((a, b) => b.length - a.length)[0];
		if (t) out.push([m.index, m.index + t.length]);
	}
	return out;
}

/** The name in pieces, the matched ones marked. */
export function marked(label: string, marks: [number, number][]) {
	const parts: { text: string; mark: boolean }[] = [];
	let at = 0;
	for (const [s, e] of marks) {
		if (s > at) parts.push({ text: label.slice(at, s), mark: false });
		parts.push({ text: label.slice(s, e), mark: true });
		at = e;
	}
	if (at < label.length) parts.push({ text: label.slice(at), mark: false });
	return parts;
}

/**
 * Bring a setting into view on its page and point it out. Pages fill in as they load (notification
 * rules, privacy), so it waits a moment for the setting to appear.
 */
export function spotlight(root: HTMLElement, entry: SettingEntry) {
	const find = (): HTMLElement | undefined => {
		if (entry.selector) return root.querySelector<HTMLElement>(entry.selector) ?? undefined;
		const anchors = [entry.anchor ?? []].flat().map(fold);
		if (!anchors.length) return;
		const text = (el: Element) => fold(el.textContent ?? '').replace(/\s+/g, ' ').trim();
		for (const a of anchors) {
			const heading = [...root.querySelectorAll<HTMLElement>('p.label')].find((el) => text(el) === a);
			if (heading) return heading;
			const row = [...root.querySelectorAll<HTMLElement>('.setting')].find((el) => text(el).startsWith(a));
			if (row) return row;
		}
		return undefined;
	};
	const show = (el: HTMLElement) => {
		// A heading points out what's under it.
		const target = el.matches('p.label') && el.nextElementSibling instanceof HTMLElement ? el.nextElementSibling : el;
		el.scrollIntoView({ block: 'center', behavior: matchMedia('(prefers-reduced-motion: reduce)').matches ? 'auto' : 'smooth' });
		target.classList.remove('spotlit');
		void target.offsetWidth;
		target.classList.add('spotlit');
		target.addEventListener('animationend', () => target.classList.remove('spotlit'), { once: true });
		const field = target.matches('input, textarea') ? target : target.querySelector<HTMLElement>('input:not([type=file]):not([type=checkbox]):not([hidden])');
		if (field && !touch) field.focus({ preventScroll: true });
	};
	const now = find();
	if (now) return void requestAnimationFrame(() => show(now));
	const watch = new MutationObserver(() => {
		const el = find();
		if (el) {
			stop();
			requestAnimationFrame(() => show(el));
		}
	});
	const timer = setTimeout(() => stop(), 2500);
	const stop = () => (watch.disconnect(), clearTimeout(timer));
	watch.observe(root, { childList: true, subtree: true });
	return stop;
}
