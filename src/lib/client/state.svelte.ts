// UI state, fed by the worker's topics.

import { untrack } from 'svelte';
import type {
	CryptoState,
	ItemOp,
	ListOp,
	PaginationState,
	RoomSummary,
	SessionState,
	Space,
	TItem,
	VerificationFlow
} from '#lib/protocol.ts';
import { applyItemOps } from '#lib/protocol.ts';
import { sdk, subscribe } from './bridge.ts';
import { forget, remembered, rememberedTimeline, rememberState, rememberTimeline, type Remembered } from './cache.ts';

// ---------------------------------------------------------------------------------------------
// Session, encryption, verification
// ---------------------------------------------------------------------------------------------

export const session = $state<{ value: SessionState }>({ value: { status: 'booting', sync: 'idle', syncing: false } });
export const crypto = $state<{ value: CryptoState }>({ value: { verification: 'unknown', recovery: 'unknown', backup: 'unknown' } });
export const verification = $state<{ value: VerificationFlow }>({ value: { step: 'idle' } });
/** Painted from what this device remembered (cache.ts), while the worker catches up. */
export const warm = $state<{ value: Remembered | undefined }>({ value: undefined });

// ---------------------------------------------------------------------------------------------
// Rooms and spaces
// ---------------------------------------------------------------------------------------------

const SPACE_ORDER = 'network.aza.chat.space_order';

class Rooms {
	order = $state.raw<string[]>([]);
	byId = $state.raw<Record<string, RoomSummary>>({});
	/** The rooms the worker has listed, as opposed to ones still shown from before it started. */
	live = $state.raw<Record<string, RoomSummary>>({});
	loaded = $state(false);
	/** Joined spaces, with `descendants` made recursive (the SDK lists one level). */
	spaces = $state.raw<Space[]>([]);

	setSpaces(list: Space[]) {
		const byId = new Map(list.map((s) => [s.id, s]));
		const closure = (id: string, seen = new Set<string>()): Set<string> => {
			if (seen.has(id)) return seen;
			seen.add(id);
			for (const d of byId.get(id)?.descendants ?? []) closure(d, seen);
			return seen;
		};
		this.spaces = list.map((s) => {
			const all = closure(s.id);
			all.delete(s.id);
			return { ...s, descendants: [...all] };
		});
	}

	get(id: string | undefined): RoomSummary | undefined {
		return id ? this.byId[id] : undefined;
	}

	/** Rooms (not spaces), in the SDK's order (most recent first). */
	all = $derived(this.order.map((id) => this.byId[id]).filter((r): r is RoomSummary => !!r && !r.isSpace));
	/** Invites to rooms and to spaces: a space is joined from here before it's in the rail. */
	invites = $derived(this.order.map((id) => this.byId[id]).filter((r): r is RoomSummary => r?.membership === 'invited'));
	joined = $derived(this.all.filter((r) => r.membership !== 'invited'));

	/** Every room that's in some joined space. */
	inSpaces = $derived(new Set(this.spaces.flatMap((s) => s.descendants)));
	/** The user's order for top-level spaces (account data); spaces not in it go last. */
	spaceOrder = $state.raw<string[]>([]);
	topSpaces = $derived.by(() => {
		const rank = new Map(this.spaceOrder.map((id, i) => [id, i]));
		return this.spaces
			.filter((s) => s.level === 0)
			.map((s, i) => ({ s, i }))
			.sort((a, b) => (rank.get(a.s.id) ?? 1e6 + a.i) - (rank.get(b.s.id) ?? 1e6 + b.i))
			.map((x) => x.s);
	});

	moveSpace(id: string, before: string | undefined) {
		const ids = this.topSpaces.map((s) => s.id).filter((x) => x !== id);
		const at = before ? ids.indexOf(before) : ids.length;
		ids.splice(at < 0 ? ids.length : at, 0, id);
		this.spaceOrder = ids;
		void sdk.setAccountData({ type: SPACE_ORDER, content: { order: ids } }).catch((e) => console.warn('[spaces] saving order failed', e));
	}

	space(id: string) {
		return this.spaces.find((s) => s.id === id);
	}

	/** A space's rooms grouped Discord-style: its own rooms, then one category per subspace. */
	categories(spaceId: string): { id: string; name: string; rooms: RoomSummary[] }[] {
		const top = this.space(spaceId);
		if (!top) return [];
		const subspaces = this.spaces.filter((s) => s.id !== spaceId && top.descendants.includes(s.id));
		// A room belongs to the deepest subspace containing it.
		const owner = new Map<string, Space>();
		for (const s of [...subspaces].sort((a, b) => a.level - b.level)) {
			for (const id of s.descendants) owner.set(id, s);
		}
		const own: RoomSummary[] = [];
		const bySpace = new Map<string, RoomSummary[]>();
		const wanted = new Set(top.descendants);
		for (const r of this.joined) {
			if (!wanted.has(r.id)) continue;
			const s = owner.get(r.id);
			if (!s) own.push(r);
			else {
				let list = bySpace.get(s.id);
				if (!list) bySpace.set(s.id, (list = []));
				list.push(r);
			}
		}
		const out = [{ id: spaceId, name: '', rooms: own }];
		for (const s of subspaces) {
			const list = bySpace.get(s.id);
			if (list?.length) out.push({ id: s.id, name: s.name, rooms: list });
		}
		return out;
	}

	/** Unread counts for the rail. */
	badge(rooms: RoomSummary[]): { mentions: number; unread: boolean } {
		let mentions = 0;
		let unread = false;
		for (const r of rooms) {
			if (r.notificationMode === 'mute') continue;
			mentions += r.unread.mentions + (r.isDm ? r.unread.notifications - r.unread.mentions : 0);
			if (r.unread.notifications > 0 || r.unread.marked || (r.notificationMode !== 'mentions' && r.unread.messages > 0)) unread = true;
		}
		return { mentions, unread };
	}

	spaceBadge(spaceId: string) {
		const s = this.space(spaceId);
		if (!s) return { mentions: 0, unread: false };
		const set = new Set(s.descendants);
		return this.badge(this.joined.filter((r) => set.has(r.id)));
	}
}

export const rooms = new Rooms();

function applyIds(list: string[], ops: ListOp[]): string[] {
	let out = list.slice();
	for (const o of ops) {
		switch (o.op) {
			case 'append': out.push(...o.ids); break;
			case 'clear': out = []; break;
			case 'pushFront': out.unshift(o.id); break;
			case 'pushBack': out.push(o.id); break;
			case 'popFront': out.shift(); break;
			case 'popBack': out.pop(); break;
			case 'insert': out.splice(o.index, 0, o.id); break;
			case 'set': out[o.index] = o.id; break;
			case 'remove': out.splice(o.index, 1); break;
			case 'truncate': out.length = Math.min(out.length, o.length); break;
			case 'reset': out = o.ids.slice(); break;
		}
	}
	return out;
}

// ---------------------------------------------------------------------------------------------
// Selection, persisted per tab in the URL hash and across sessions in localStorage.
// ---------------------------------------------------------------------------------------------

/** `chats` (every conversation) or a space's id. */
export type Place = 'chats' | string;

function load<T>(key: string, fallback: T): T {
	try {
		const v = localStorage.getItem(key);
		return v ? (JSON.parse(v) as T) : fallback;
	} catch {
		return fallback;
	}
}
function save(key: string, value: unknown) {
	try {
		localStorage.setItem(key, JSON.stringify(value));
	} catch {}
}

/** The settings pane's sections: the open chat's (the gear), or your account's (your avatar). */
export type ChatSettingsTab = 'chat' | 'room' | 'access' | 'roles' | 'room-emoji' | 'room-notifications';
export type AccountSettingsTab = 'home' | 'account' | 'notifications' | 'appearance' | 'emoji' | 'security' | 'sessions' | 'keyboard';
export type SettingsTab = ChatSettingsTab | AccountSettingsTab;
const CHAT_TABS: readonly ChatSettingsTab[] = ['chat', 'room', 'access', 'roles', 'room-emoji', 'room-notifications'];
export const isChatTab = (t: SettingsTab | undefined): t is ChatSettingsTab => !!t && (CHAT_TABS as readonly string[]).includes(t);

class Ui {
	place = $state<Place>(load('ui.place', 'chats'));
	roomId = $state<string | undefined>(undefined);
	threadRoot = $state<string | undefined>(undefined);
	members = $state<boolean>(load('ui.members', true));
	/** Last room opened in each place. */
	lastRoom = $state<Record<string, string>>(load('ui.lastRoom', {}));
	/** Rooms in the order you last opened them, the latest first: ⌘K lists them so. */
	recent = $state<string[]>(load('ui.recent', []));
	/** The rooms opened in this tab, for going back (⌘[) and forward (⌘]) through them. */
	private trail: string[] = [];
	private trailAt = -1;
	private travelling = false;
	/** On narrow screens: which column shows. */
	mobileView = $state<'list' | 'room'>('list');
	/** The pinned messages pane is open. */
	pins = $state(false);
	/** The search pane is open. */
	search = $state(false);
	/** The open chat's settings, in the right sidebar, on this section (its gear). */
	settingsTab = $state<ChatSettingsTab | undefined>(undefined);
	/** Your settings, in the left sidebar in place of the chats, on this page (your avatar). */
	account = $state<AccountSettingsTab | undefined>(undefined);
	/** A setting to bring into view and point out once its page shows: a settings search's pick. */
	spotlight = $state<{ id: string; n: number }>();
	callRoom = $state<string | undefined>(undefined);
	callVoice = $state(false);

	constructor() {
		// Narrow screens show members over the conversation: start with them closed.
		if (typeof innerWidth === 'number' && innerWidth < 1280) this.members = false;
		const fromHash = decodeURIComponent(location.hash.slice(1));
		if (fromHash.startsWith('!')) this.roomId = fromHash;
		else this.roomId = this.lastRoom[this.place];
		if (this.roomId) {
			this.trail = [this.roomId];
			this.trailAt = 0;
		}
	}

	/** A message to show: the open room scrolls to it, loading history around it if needed. */
	focus = $state<{ roomId: string; eventId: string; n: number }>();
	jump(roomId: string, eventId: string) {
		this.reveal(roomId);
		this.focus = { roomId, eventId, n: (this.focus?.n ?? 0) + 1 };
	}

	go(place: Place) {
		this.account = undefined;
		this.place = place;
		save('ui.place', place);
		this.open(this.lastRoom[place]);
		this.mobileView = 'list';
	}

	open(roomId: string | undefined, opts: { place?: Place } = {}) {
		if (opts.place) {
			this.place = opts.place;
			save('ui.place', opts.place);
		}
		if (this.roomId !== roomId) this.threadRoot = undefined;
		this.roomId = roomId;
		if (roomId) {
			this.lastRoom = { ...this.lastRoom, [this.place]: roomId };
			save('ui.lastRoom', this.lastRoom);
			this.mobileView = 'room';
			if (this.recent[0] !== roomId) {
				this.recent = [roomId, ...this.recent.filter((r) => r !== roomId)].slice(0, 50);
				save('ui.recent', this.recent);
			}
			if (!this.travelling && this.trail[this.trailAt] !== roomId) {
				this.trail = [...this.trail.slice(0, this.trailAt + 1), roomId].slice(-100);
				this.trailAt = this.trail.length - 1;
			}
		}
		history.replaceState(history.state, '', roomId ? `#${encodeURIComponent(roomId)}` : location.pathname);
	}

	/** Back (`by` -1) or forward (1) through the rooms opened in this tab. */
	travel(by: -1 | 1) {
		const at = this.trailAt + by;
		const id = this.trail[at];
		if (!id) return false;
		this.trailAt = at;
		this.travelling = true;
		try {
			this.reveal(id);
		} finally {
			this.travelling = false;
		}
		return true;
	}

	/** Open a room from anywhere, switching to the place it lives in. */
	reveal(roomId: string) {
		// Stay in the current space if the room is in it; Chats has everything.
		const space = this.place === 'chats' ? undefined : rooms.space(this.place);
		this.open(roomId, { place: space?.descendants.includes(roomId) ? this.place : 'chats' });
	}

	openThread(root: string | undefined) {
		if (root) {
			this.closePanes();
			save('ui.members', false);
		}
		this.threadRoot = root;
	}

	toggleMembers() {
		this.togglePane('members');
	}

	/** The side pane on show: one at a time, a thread first. */
	get pane(): 'thread' | 'settings' | 'search' | 'pins' | 'members' | undefined {
		return this.threadRoot ? 'thread' : this.settingsTab ? 'settings' : this.search ? 'search' : this.pins ? 'pins' : this.members ? 'members' : undefined;
	}

	/**
	 * Settings on a section; its button again closes them. A chat's are in the right sidebar, yours
	 * take the left one's place (on a phone, the list's: back to it from a conversation).
	 */
	openSettings(tab: SettingsTab = 'chat', toggle = false) {
		if (!isChatTab(tab)) {
			this.account = toggle && this.account ? undefined : tab;
			if (this.account) this.mobileView = 'list';
			return;
		}
		const showing = this.pane === 'settings';
		this.closePanes();
		if (!(toggle && showing)) this.settingsTab = tab;
		save('ui.members', this.members);
	}

	/** A setting found by search: its page, then the setting itself, pointed out. */
	showSetting(page: AccountSettingsTab, id?: string) {
		this.account = page;
		this.mobileView = 'list';
		if (id) this.spotlight = { id, n: (this.spotlight?.n ?? 0) + 1 };
	}

	/** Its button: shows that pane in place of any other, or closes it if it's the one showing. */
	togglePane(p: 'search' | 'pins' | 'members' | 'settings') {
		if (p === 'settings') return this.openSettings('chat', true);
		const showing = this.pane === p;
		this.closePanes();
		if (!showing) this[p === 'members' ? 'members' : p] = true;
		save('ui.members', this.members);
	}

	/** A call in a room. Where a pane would cover it (below 1100px, panes float over the room), the pane goes. */
	call(roomId: string, voice: boolean) {
		if (typeof innerWidth === 'number' && innerWidth < 1100) this.closePanes();
		this.callVoice = voice;
		this.callRoom = roomId;
	}

	/** One pane at a time: closing it leaves none, rather than revealing one underneath. */
	private closePanes() {
		this.threadRoot = undefined;
		this.settingsTab = undefined;
		this.search = false;
		this.pins = false;
		this.members = false;
	}
}

export const ui = new Ui();

// ---------------------------------------------------------------------------------------------
// Timelines
// ---------------------------------------------------------------------------------------------

export class TimelineView {
	items = $state.raw<TItem[]>([]);
	pagination = $state<PaginationState>('idle');
	/** Newer history, for a timeline around an event; `end` once it reaches the present. */
	forward = $state<'idle' | 'loading' | 'end'>('end');
	ready = $state(false);
	/**
	 * Where you'd read up to (your fully-read marker): the "New" divider goes after it. Placed here
	 * rather than by the SDK, which misplaces its divider when it fills a gap in the history.
	 */
	fullyRead = $state<string>();
	/** The SDK's list while it's held back (see `diff`): later diffs apply to it. */
	private held: TItem[] | undefined;
	private stop: () => void;

	constructor(
		public roomId: string,
		public threadRoot?: string
	) {
		const key = (threadRoot ? `timeline:${roomId}|${threadRoot}` : `timeline:${roomId}`) as `timeline:${string}`;
		if (threadRoot?.startsWith('at:')) this.forward = 'idle';
		// Untracked: this runs inside whatever effect creates the view, which mustn't come to
		// depend on the session and rebuild the timeline whenever it changes.
		const me = untrack(() => session.value.userId ?? '');
		if (!threadRoot || threadRoot.startsWith('at:'))
			sdk.api({ method: 'GET', path: `/_matrix/client/v3/user/${encodeURIComponent(me)}/rooms/${encodeURIComponent(roomId)}/account_data/m.fully_read` })
				.then((r: { event_id?: string }) => (this.fullyRead ??= r.event_id))
				.catch(() => {});
		// The room's last messages as this device remembers them, until the worker's arrive.
		const live = !threadRoot;
		if (live)
			void rememberedTimeline(roomId).then((items) => {
				if (items && !this.ready && !this.stopped) {
					this.items = items;
					this.ready = true;
				}
			});
		this.stop = subscribe(key, (ev) => {
			switch (ev.kind) {
				case 'snapshot':
					this.items = ev.items;
					this.pagination = ev.pagination;
					this.ready = true;
					break;
				case 'diff': {
					const next = applyItems(this.held ?? this.items, ev.ops);
					// The SDK empties its cache when the ignore list changes, then refills. Keep what's
					// on screen until the refill arrives, instead of flashing an empty room.
					if (!next.some((i) => i.kind === 'event') && this.items.some((i) => i.kind === 'event')) {
						this.held = next;
						this.paginate();
						break;
					}
					this.held = undefined;
					this.items = next;
					break;
				}
				case 'pagination':
					this.pagination = ev.state;
					break;
			}
			if (live && ev.kind !== 'pagination') rememberTimeline(roomId, this.items);
		});
	}

	private stopped = false;

	/** A page failed: not before then again (offline, the view would ask every frame). */
	private retryAt = 0;

	paginate(count = 40) {
		if (this.pagination !== 'idle' || Date.now() < this.retryAt) return;
		this.pagination = 'loading';
		sdk.paginate({ roomId: this.roomId, threadRoot: this.threadRoot, count }).then(
			(hitStart) => (this.pagination = hitStart ? 'start' : 'idle'),
			(e) => {
				console.warn('[timeline] paginate failed', e);
				this.retryAt = Date.now() + 2000;
				this.pagination = 'idle';
				setTimeout(() => !this.stopped && this.paginate(count), 2000);
			}
		);
	}

	/** Mark everything read, and move the divider out of the way. */
	markAllRead() {
		const last = this.items.findLast((i) => i.kind === 'event' && !!i.eventId);
		if (last?.kind === 'event') this.fullyRead = last.eventId;
		return sdk.markRead({ roomId: this.roomId, fully: true }).catch(() => {});
	}

		paginateForward(count = 40) {
		if (this.forward !== 'idle' || !this.threadRoot) return;
		this.forward = 'loading';
		sdk.paginateForward({ roomId: this.roomId, threadRoot: this.threadRoot, count }).then(
			(atEnd) => (this.forward = atEnd ? 'end' : 'idle'),
			() => (this.forward = 'idle')
		);
	}

	destroy() {
		this.stopped = true;
		this.stop();
	}
}

// Opening a room starts its timeline in the worker, which takes a moment. A room you're about to
// open (the pointer rests on it, or presses it) gets a head start; the worker keeps it a minute
// after, so a quick look and back is instant too.
const warming = new Map<string, () => void>();
export function prefetchRoom(roomId: string) {
	if (warming.has(roomId) || ui.roomId === roomId) return;
	const stop = subscribe(`timeline:${roomId}`, () => {});
	warming.set(roomId, stop);
	setTimeout(() => {
		warming.delete(roomId);
		stop();
	}, 15_000);
}

const applyItems = (items: TItem[], ops: ItemOp[]): TItem[] => applyItemOps(items.slice(), ops);

// ---------------------------------------------------------------------------------------------
// Wiring
// ---------------------------------------------------------------------------------------------

/** Paint from what this device remembered: called before the worker's first word. */
export async function rememberedStart(): Promise<void> {
	const r = await remembered();
	if (!r || session.value.status === 'ready') return;
	warm.value = r;
	session.value = { status: 'restoring', userId: r.userId, homeserver: r.homeserver, displayName: r.displayName, avatarUrl: r.avatarUrl, sync: 'idle', syncing: false };
	rooms.order = r.order;
	rooms.byId = Object.fromEntries(r.rooms.map((x) => [x.id, x]));
	rooms.spaces = r.spaces;
	rooms.spaceOrder = r.spaceOrder;
}

export function start() {
	let orderLoaded = false;
	let remembering = false;
	subscribe('session', (s) => {
		const w = warm.value;
		if (w && s.userId && s.userId !== w.userId) {
			// Someone else now: what was remembered isn't theirs.
			warm.value = undefined;
			void forget();
		}
		// While the worker starts it doesn't know who's signed in yet; the remembered user stands in.
		session.value = warm.value && !s.userId && (s.status === 'booting' || s.status === 'restoring') ? { ...session.value, ...s, userId: warm.value.userId, status: 'restoring' } : s;
		if (s.status === 'signedOut') {
			warm.value = undefined;
			void forget();
		}
		// Signed in: should the worker restart, what's on screen stays while it restores.
		if (s.status === 'ready' && s.userId && !warm.value) warm.value = { userId: s.userId, homeserver: s.homeserver, displayName: s.displayName, avatarUrl: s.avatarUrl, order: [], rooms: [], spaces: [], spaceOrder: [] };
		if (s.status === 'ready' && !remembering) {
			remembering = true;
			$effect.root(() => {
				$effect(() => {
					const snapshot: Remembered = {
						userId: session.value.userId ?? '',
						homeserver: session.value.homeserver,
						displayName: session.value.displayName,
						avatarUrl: session.value.avatarUrl,
						order: rooms.order,
						rooms: rooms.order.map((id) => rooms.byId[id]).filter((r): r is RoomSummary => !!r),
						spaces: rooms.spaces,
						spaceOrder: rooms.spaceOrder
					};
					if (rooms.loaded && snapshot.userId) rememberState(() => snapshot);
				});
			});
		}
		if (s.status === 'ready' && !orderLoaded) {
			orderLoaded = true;
			void import('./emotes.svelte.ts').then(({ emotes }) => emotes.load()).catch(() => {});
			void import('./people.svelte.ts').then(({ people }) => people.loadIgnored()).catch(() => {});
			void import('./reactions.svelte.ts').then(({ reactions }) => reactions.load()).catch(() => {});
			sdk.getAccountData(SPACE_ORDER)
				.then((d) => {
					const order = (d as { order?: unknown } | undefined)?.order;
					if (Array.isArray(order)) rooms.spaceOrder = order.filter((x): x is string => typeof x === 'string');
				})
				.catch(() => {});
		}
	});
	subscribe('crypto', (s) => {
		crypto.value = s;
	});
	subscribe('verification', (s) => {
		verification.value = s;
	});
	// A worker that has only just started knows no spaces or rooms yet: keep what was remembered
	// on screen until it has some (or has loaded and there are none).
	subscribe('spaces', (s) => {
		if (s.length || !warm.value || rooms.loaded) rooms.setSpaces(s);
	});
	let liveOrder: string[] = [];
	let liveById: Record<string, RoomSummary> = {};
	/** What was on screen when a worker started over (or what was remembered): shown until it has loaded. */
	let fallback: { order: string[]; byId: Record<string, RoomSummary> } | undefined;
	subscribe('rooms', (ev) => {
		if (ev.kind === 'snapshot') {
			liveOrder = ev.order;
			liveById = {};
			for (const r of ev.rooms) liveById[r.id] = r;
		} else {
			if (ev.ops.length) liveOrder = applyIds(liveOrder, ev.ops);
			if (ev.rooms.length) {
				liveById = { ...liveById };
				for (const r of ev.rooms) liveById[r.id] = r;
			}
		}
		rooms.live = liveById;
		if (warm.value && !ev.loaded && !liveOrder.length) fallback ??= { order: rooms.order, byId: rooms.byId };
		if (fallback && !ev.loaded) {
			// The worker's list arrives in parts: keep the rest of what's on screen until it's all there,
			// so the list doesn't shrink and the open room doesn't vanish.
			const live = new Set(liveOrder);
			rooms.order = [...liveOrder, ...fallback.order.filter((id) => !live.has(id))];
			rooms.byId = { ...fallback.byId, ...liveById };
		} else {
			fallback = undefined;
			if (rooms.order !== liveOrder) rooms.order = liveOrder;
			if (rooms.byId !== liveById) rooms.byId = liveById;
		}
		rooms.loaded = ev.loaded;
	});
}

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
