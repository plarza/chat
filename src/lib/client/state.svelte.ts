import { goto } from '$app/navigation';
import type { CryptoState, SessionState, VerificationFlow, OutgoingMessage } from '#lib/protocol.ts';
import { sdk, subscribe } from './bridge.ts';
import { forget, remembered, rememberState, type Remembered } from './cache.ts';
import { rooms, SPACE_ORDER } from './rooms.svelte.ts';
import { prepareRoom, sendText } from './timeline.svelte.ts';
export { rooms };
export { TimelineView } from './timeline.svelte.ts';

export const session = $state<{ value: SessionState }>({ value: { status: 'booting', sync: 'idle', syncing: false } });
export const crypto = $state<{ value: CryptoState }>({ value: { verification: 'unknown', recovery: 'unknown', backup: 'unknown' } });
export const verification = $state<{ value: VerificationFlow }>({ value: { step: 'idle' } });
export const warm = $state<{ value: Remembered | undefined }>({ value: undefined });

// Invalidate component-local selections and in-flight work on an account change.
export const account = $state({ revision: 0 });
let epoch = 0;
let identity: string | undefined;
export async function rememberedStart() {
	const opening = epoch;
	const cached = startup;
	startup = undefined;
	const stored = await (cached ?? remembered(ui.roomId));
	if (!stored || epoch !== opening || rooms.loaded || rooms.order.length || !['booting', 'restoring'].includes(session.value.status)) return;
	rooms.restore(stored);
	warm.value = stored;
	session.value = { status: 'restoring', userId: stored.userId, deviceId: stored.deviceId, homeserver: stored.homeserver, displayName: stored.displayName,
		avatarUrl: stored.avatarUrl, sync: 'idle', syncing: false };
}

function remember() {
	const { userId, deviceId, homeserver, displayName, avatarUrl } = session.value;
	if (!rooms.loaded || !userId || identity !== userId) return;
	const { order, spaces, spaceOrder } = rooms;
	rememberState(() => ({
		userId, deviceId, homeserver, displayName, avatarUrl, order, spaces, spaceOrder,
		rooms: order.flatMap((id) => rooms.get(id) ?? [])
	}));
}

async function accountData(token: number) {
	void import('./emotes.svelte.ts').then(({ emotes }) => token === epoch ? emotes.load() : undefined).catch(() => {});
	void import('./people.svelte.ts').then(({ people }) => token === epoch ? people.loadIgnored() : undefined).catch(() => {});
	void import('./reactions.svelte.ts').then(({ reactions }) => token === epoch ? reactions.load() : undefined).catch(() => {});
	const current = rooms.spaceOrder;
	const data = await sdk.getAccountData(SPACE_ORDER).catch(() => undefined) as { order?: unknown } | undefined;
	if (epoch === token && current === rooms.spaceOrder && Array.isArray(data?.order)) {
		rooms.spaceOrder = data.order.filter((s): s is string => typeof s === 'string');
		remember();
	}
}

function transition(next: SessionState) {
	const prior = warm.value;
	const changed = prior && (
		(next.userId && next.userId !== prior.userId) ||
		(next.deviceId && prior.deviceId && next.deviceId !== prior.deviceId) ||
		(next.homeserver && prior.homeserver && next.homeserver !== prior.homeserver)
	);
	if (next.status === 'signedOut' || changed) {
		account.revision++;
		epoch++;
		startup = undefined;
		if (prior) ui.reset();
		identity = undefined;
		warm.value = undefined;
		rooms.reset();
		verification.value = { step: 'idle' };
		crypto.value = { verification: 'unknown', recovery: 'unknown', backup: 'unknown' };
		void forget();
	}
	if (warm.value && !next.userId && (next.status === 'booting' || next.status === 'restoring')) {
		session.value = { ...session.value, status: 'restoring' };
		return;
	}
	session.value = next;
	if (next.status !== 'ready' || !next.userId) return;
	if (identity !== next.userId) {
		identity = next.userId;
		const token = ++epoch;
		warm.value = { userId: identity, deviceId: next.deviceId, homeserver: next.homeserver, order: [], rooms: [], spaces: [], spaceOrder: [] };
		void accountData(token);
	}
	remember();
}

export function start() {
	const stops = [
		subscribe('session', transition),
		subscribe('crypto', (value) => { crypto.value = value; }),
		subscribe('verification', (value) => { verification.value = value; }),
		subscribe('spaces', (list) => {
			if (list.length || rooms.loaded || !warm.value) rooms.setSpaces(list);
			remember();
		}),
		subscribe('rooms', (update) => { rooms.apply(update); remember(); })
	];
	return () => { epoch++; for (const stop of stops) stop(); };
}
/** The settings pane's sections: the open chat's (the gear), or your account's (your avatar). */
export type ChatSettingsTab = 'chat' | 'room' | 'access' | 'roles' | 'room-emoji' | 'room-notifications';
export type AccountSettingsTab = 'home' | 'account' | 'notifications' | 'appearance' | 'emoji' | 'security' | 'sessions' | 'keyboard';
export type SettingsTab = ChatSettingsTab | AccountSettingsTab;
const CHAT_TABS: readonly ChatSettingsTab[] = ['chat', 'room', 'access', 'roles', 'room-emoji', 'room-notifications'];
export const isChatTab = (t: SettingsTab | undefined): t is ChatSettingsTab => !!t && (CHAT_TABS as readonly string[]).includes(t);

/** Only one pane can cover the conversation. Its selection belongs to that pane. */
type Pane =
	| { kind: 'members' | 'search' | 'pins' }
	| { kind: 'thread'; root: string }
	| { kind: 'settings'; tab: ChatSettingsTab }
	| { kind: 'manage'; roomId: string };

function read<T>(key: string, fallback: T): T {
	try { return JSON.parse(localStorage.getItem('ui.' + key) ?? 'null') ?? fallback; }
	catch { return fallback; }
}

const preferences = new Map<string, unknown>();
let scheduled: ReturnType<typeof setTimeout> | undefined;
function persistSelection() {
	clearTimeout(scheduled);
	scheduled = undefined;
	for (const [key, value] of preferences) {
		try { localStorage.setItem('ui.' + key, JSON.stringify(value)); } catch {}
	}
	preferences.clear();
}
function save(key: string, value: unknown) {
	preferences.set(key, value);
	scheduled ??= setTimeout(persistSelection, 100);
}
window.addEventListener('pagehide', persistSelection);

function linkedRoom() {
	try {
		const room = decodeURIComponent(location.hash.slice(1));
		if (room.startsWith('!')) return room;
	} catch {}
	return undefined;
}

class Navigation {
	place = $state(read('place', 'chats'));
	private last = read<Record<string, string>>('lastRoom', {});
	roomId = $state<string | undefined>(linkedRoom() ?? this.last[this.place]);
	pane = $state.raw<Pane | undefined>(innerWidth >= 1280 && read('members', true) ? { kind: 'members' } : undefined);
	recent = $state.raw<string[]>(read('recent', []));
	mobileView = $state<'list' | 'room'>('list');
	account = $state<AccountSettingsTab>();
	spotlight = $state<{ id: string; n: number }>();
	focus = $state<{ roomId: string; eventId: string }>();
	callRoom = $state<string>();
	callVoice = $state(false);
	private visits = this.roomId ? [this.roomId] : [];
	private at = this.visits.length - 1;
	private revision = 0;

	private select(place: string, id: string | undefined, record: boolean) {
		if (place !== this.place) { this.place = place; save('place', place); }
		if (this.roomId !== id) {
			if (this.pane?.kind === 'thread' || this.pane?.kind === 'manage') this.closePane();
			this.focus = undefined;
			if (id && rooms.get(id)?.membership === 'joined') prepareRoom(id);
		}
		this.roomId = id;
		if (id) {
			this.mobileView = 'room';
			this.last[place] = id;
			save('lastRoom', this.last);
			if (this.recent[0] !== id) {
				this.recent = [id, ...this.recent.filter((item) => item !== id)].slice(0, 50);
				save('recent', this.recent);
			}
			if (record && this.visits[this.at] !== id) {
				this.visits.splice(this.at + 1);
				this.visits.push(id);
				if (this.visits.length > 100) this.visits.shift();
				this.at = this.visits.length - 1;
			}
		} else this.mobileView = 'list';
		// Navigation renders synchronously. Collapse URL changes in the same turn.
		const n = ++this.revision;
		queueMicrotask(() => {
			if (n !== this.revision) return;
			const url = id ? '#' + encodeURIComponent(id) : location.pathname;
			void goto(url, { shallow: true, replace: true });
		});
	}

	open(roomId?: string, options: { place?: string } = {}) {
		this.select(options.place ?? this.place, roomId, true);
	}
	go(place: string) {
		this.account = undefined;
		this.select(place, this.last[place], true);
		this.mobileView = 'list';
	}
	private locationOf(id: string) {
		return rooms.space(this.place)?.descendants.includes(id) ? this.place : 'chats';
	}
	travel(step: 1 | -1) {
		const target = this.visits[this.at + step];
		if (!target) return false;
		this.at += step;
		this.select(this.locationOf(target), target, false);
		return true;
	}
	reveal(id: string) { this.select(this.locationOf(id), id, true); }
	jump(roomId: string, eventId: string) {
		this.reveal(roomId);
		if (innerWidth < 1100) this.closePane();
		this.focus = { roomId, eventId };
	}
	private panel(pane?: Pane) {
		this.pane = pane;
		save('members', pane?.kind === 'members');
	}
	closePane() { this.panel(); }
	openThread(root?: string) { if (root) this.panel({ kind: 'thread', root }); }
	togglePane(kind: 'search' | 'pins' | 'members') { this.panel(this.pane?.kind === kind ? undefined : { kind }); }
	openRoomSettings(roomId: string) {
		if (roomId === this.roomId && !rooms.get(roomId)?.isSpace) this.openSettings('chat');
		else this.panel({ kind: 'manage', roomId });
	}
	openSettings(tab: SettingsTab = 'chat', toggle = false) {
		if (isChatTab(tab)) this.panel(toggle && this.pane?.kind === 'settings' ? undefined : { kind: 'settings', tab });
		else if (toggle && this.account) this.account = undefined;
		else this.showSetting(tab);
	}
	showSetting(page: AccountSettingsTab, id?: string) {
		this.account = page;
		this.mobileView = 'list';
		if (id) this.spotlight = { id, n: (this.spotlight?.n ?? 0) + 1 };
	}
	call(roomId: string, voice: boolean) {
		if (innerWidth < 1100) this.closePane();
		this.callVoice = voice;
		this.callRoom = roomId;
	}
	reset() {
		this.at = -1;
		this.visits = [];
		this.place = 'chats';
		this.last = {};
		this.recent = [];
		this.spotlight = this.focus = this.account = this.callRoom = this.roomId = undefined;
		this.callVoice = false;
		if (linkedRoom()) void goto(location.pathname + location.search, { shallow: true, replace: true });
		this.mobileView = 'list';
		this.pane = undefined;
		this.revision++;
		for (const key of ['recent', 'lastRoom', 'place']) {
			preferences.delete(key);
			try { localStorage.removeItem('ui.' + key); } catch {}
		}
	}
}

export const ui = new Navigation();
// Begin reading while the remaining view modules initialize.
let startup = import.meta.env.VITE_DEMO === '1' ? undefined : remembered(ui.roomId);
export function prefetchRoom(id: string) {
	if (id !== ui.roomId && rooms.get(id)?.membership === 'joined') prepareRoom(id);
}
export function sendMessage(message: OutgoingMessage) { return sendText(message, session.value); }
/** Display name for a user, from the room's heroes or the id's localpart. */
export function shortName(userId: string) {
	return userId.replace(/^@/, '').split(':')[0];
}

if (import.meta.env.DEV) (globalThis as Record<string, unknown>).__chat = { rooms, session, crypto, ui, sdk };

/**
 * Whether someone answers to a search: their name, or their id's local part. The server only
 * counts once the search has a colon in it, or "m" would match everyone at example.org.
 */
export function personMatches(userId: string, displayName: string | undefined, query: string) {
	const q = query.trim().toLowerCase();
	if (!q) return true;
	if (displayName?.toLowerCase().includes(q)) return true;
	const id = userId.toLowerCase();
	return q.includes(':') ? id.includes(q.replace(/^@?/, '@')) || id.includes(q) : shortName(id).includes(q.replace(/^@/, ''));
}
