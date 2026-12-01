// The room list: the SDK's RoomListService entries, turned into plain summaries.
//
// The worker keeps every Room object; the UI gets summaries plus ops on the ordered id list
// (the SDK's own order: most recent activity first). Spaces, DMs and favourites are views the
// UI derives from that one list.

import type { ListOp, Membership, MessagePreview, NotificationMode, RoomSummary, RoomsEvent } from '#lib/protocol.ts';
import { broadcast, emitDelta, handle, setSnapshot } from './hub';
import { ctx, requireClient, whenReady, whenStopped } from './session';
import { noticeSummary } from './notify';
import { thumbOf, itemContent, previewText, profileOf, ts } from './convert';
import { lastMessage } from './timeline';
import {
	EncryptionState,
	LatestEventValue_Tags,
	Membership as SdkMembership,
	RoomListEntriesDynamicFilterKind,
	RoomListEntriesUpdate_Tags,
	RoomListLoadingState,
	RoomNotificationMode,
	type LatestEventValue,
	type RoomInfo,
	type RoomInterface,
	type RoomListEntriesUpdate,
	type TaskHandleInterface
} from './sdk';

const PAGE = 500;

const rooms = new Map<string, RoomInterface>();
const summaries = new Map<string, RoomSummary>();
let order: string[] = [];
let loaded = false;
/** The SDK says the list has loaded; "loaded" goes out once its entries have arrived too. */
let loadingDone = false;
let entriesSeen = false;

// The UI reads "loaded" as "the list is there": the SDK's loading state can come before any
// entries do, so it waits for both.
function announceLoaded() {
	if (loaded || !loadingDone || !entriesSeen) return;
	loaded = true;
	snapshot();
	emitDelta('rooms', { kind: 'delta', ops: [], rooms: [], loaded } satisfies RoomsEvent);
}
let handles: TaskHandleInterface[] = [];
let queue: Promise<unknown> = Promise.resolve();
/** In order, and one failure doesn't stop the rest: the chain never stays rejected. */
function serially(fn: () => unknown) {
	queue = queue.then(fn).catch((e) => console.warn('[rooms] update failed', e));
}

export function getRoom(roomId: string): RoomInterface {
	const room = rooms.get(roomId) ?? requireClient().getRoom(roomId);
	if (!room) throw new Error(`Unknown room ${roomId}`);
	return room;
}

const membership: Record<number, Membership> = {
	[SdkMembership.Invited]: 'invited',
	[SdkMembership.Joined]: 'joined',
	[SdkMembership.Left]: 'left',
	[SdkMembership.Knocked]: 'knocked',
	[SdkMembership.Banned]: 'banned'
};

const notificationMode: Record<number, NotificationMode> = {
	[RoomNotificationMode.AllMessages]: 'all',
	[RoomNotificationMode.MentionsAndKeywordsOnly]: 'mentions',
	[RoomNotificationMode.Mute]: 'mute'
};

function latest(value: LatestEventValue): MessagePreview | undefined {
	switch (value.tag) {
		case LatestEventValue_Tags.Remote:
		case LatestEventValue_Tags.Local: {
			const v = value.inner;
			const profile = profileOf(v.profile);
			const content = itemContent(v.content, profile.name ?? v.sender);
			return {
				senderId: v.sender,
				senderName: profile.name,
				isOwn: value.tag === LatestEventValue_Tags.Local || (v as { isOwn?: boolean }).isOwn === true,
				text: previewText(v.content),
				ts: ts(v.timestamp),
				sending: value.tag === LatestEventValue_Tags.Local,
				isEvent: content.type === 'notice' || content.type === 'call',
				update: content.type === 'notice' && !!content.update,
				thumb: thumbOf(content)
			};
		}
		default:
			return undefined;
	}
}

async function summarize(room: RoomInterface): Promise<RoomSummary> {
	const t0 = Date.now();
	const id = room.id();
	const timer = setTimeout(() => broadcast({ t: 'log', level: 'warn', message: `[rooms] summary still pending after 5s ${id}` }), 5000);
	try {
		const info = await room.roomInfo();
		const value = await room.latestEvent();
		return fromInfo(info, value);
	} finally {
		clearTimeout(timer);
		if (Date.now() - t0 > 5000) broadcast({ t: 'log', level: 'warn', message: `[rooms] summary took ${Date.now() - t0} ${id}` });
	}
}

function fromInfo(info: RoomInfo, value: LatestEventValue): RoomSummary {
	const heroes = info.heroes.map((h) => ({ userId: h.userId, displayName: h.displayName, avatarUrl: h.avatarUrl }));
	const isDm = info.isDm;
	const dmHero = isDm && heroes.length === 1 ? heroes[0] : undefined;
	return {
		id: info.id,
		name: info.displayName ?? info.rawName ?? info.canonicalAlias ?? info.id,
		avatarUrl: info.avatarUrl ?? dmHero?.avatarUrl,
		topic: info.topic,
		alias: info.canonicalAlias,
		isDm,
		isSpace: info.isSpace,
		isEncrypted: info.encryptionState === EncryptionState.Encrypted,
		isPublic: info.isPublic,
		isFavourite: info.isFavourite,
		isLowPriority: info.isLowPriority,
		membership: membership[info.membership] ?? 'joined',
		inviterId: info.inviter?.userId,
		inviterName: info.inviter?.displayName,
		heroes,
		memberCount: Number(info.joinedMembersCount),
		unread: {
			messages: Number(info.numUnreadMessages),
			notifications: Number(info.numUnreadNotifications),
			mentions: Number(info.numUnreadMentions),
			marked: info.isMarkedUnread
		},
		notificationMode:
			info.cachedUserDefinedNotificationMode === undefined ? undefined : notificationMode[info.cachedUserDefinedNotificationMode],
		latest: latest(value),
		call: { active: info.hasRoomCall, participants: info.activeRoomCallParticipants },
		successor: info.successorRoom?.roomId,
		pinned: info.pinnedEventIds
	};
}

function apply(updates: RoomListEntriesUpdate[]) {
	// Summaries are built asynchronously, but ops must be applied in order.
	serially(async () => {
		const ops: ListOp[] = [];
		const changed: RoomInterface[] = [];
		const track = (room: RoomInterface) => {
			rooms.set(room.id(), room);
			changed.push(room);
			return room.id();
		};
		for (const u of updates) {
			switch (u.tag) {
				case RoomListEntriesUpdate_Tags.Append:
					ops.push({ op: 'append', ids: u.inner.values.map(track) });
					break;
				case RoomListEntriesUpdate_Tags.Clear:
					ops.push({ op: 'clear' });
					break;
				case RoomListEntriesUpdate_Tags.PushFront:
					ops.push({ op: 'pushFront', id: track(u.inner.value) });
					break;
				case RoomListEntriesUpdate_Tags.PushBack:
					ops.push({ op: 'pushBack', id: track(u.inner.value) });
					break;
				case RoomListEntriesUpdate_Tags.PopFront:
					ops.push({ op: 'popFront' });
					break;
				case RoomListEntriesUpdate_Tags.PopBack:
					ops.push({ op: 'popBack' });
					break;
				case RoomListEntriesUpdate_Tags.Insert:
					ops.push({ op: 'insert', index: u.inner.index, id: track(u.inner.value) });
					break;
				case RoomListEntriesUpdate_Tags.Set:
					ops.push({ op: 'set', index: u.inner.index, id: track(u.inner.value) });
					break;
				case RoomListEntriesUpdate_Tags.Remove:
					ops.push({ op: 'remove', index: u.inner.index });
					break;
				case RoomListEntriesUpdate_Tags.Truncate:
					ops.push({ op: 'truncate', length: u.inner.length });
					break;
				case RoomListEntriesUpdate_Tags.Reset:
					ops.push({ op: 'reset', ids: u.inner.values.map(track) });
					break;
			}
		}
		order = applyOps(order, ops);
		const fresh = await Promise.all(
			[...new Set(changed)].map((room) =>
				summarize(room).catch((e) => {
					console.warn('[rooms] summary failed', e);
					return undefined;
				})
			)
		);
		const updated = fresh.filter((s): s is RoomSummary => !!s).map(settle);
		for (const s of updated) {
			summaries.set(s.id, s);
			noticeSummary(s, loaded);
		}
		emitDelta('rooms', { kind: 'delta', ops, rooms: updated, loaded } satisfies RoomsEvent);
		snapshot();
		entriesSeen = true;
		announceLoaded();
	});
}

// The SDK works out each room's latest message from its event cache, and empties that cache
// whenever the ignore list changes. Keep showing the last message we knew rather than none, and
// load a little history for any room without one so its latest message comes back.
const backfilled = new Set<string>();
const backfills: string[] = [];
let backfilling = 0;

function settle(s: RoomSummary): RoomSummary {
	if (s.latest?.update) return withLastMessage(s);
	if (s.latest || s.membership !== 'joined' || s.isSpace) return s;
	const known = summaries.get(s.id)?.latest;
	if (!backfilled.has(s.id)) {
		backfilled.add(s.id);
		backfills.push(s.id);
		void backfill();
	}
	return known ? { ...s, latest: known } : s;
}

// The SDK's latest event can be a chat update ("aiden accepted an invite"). For Show chat updates
// off, a summary whose latest is one also carries the message before it: the one known already,
// or one looked up in the room's history, a room at a time.
const lookedUp = new Set<string>();
const lookups: string[] = [];
let lookingUp = false;

function withLastMessage(s: RoomSummary): RoomSummary {
	const before = summaries.get(s.id);
	const known = before?.latest && !before.latest.update ? before.latest : before?.lastMessage;
	if (known) return { ...s, lastMessage: known };
	if (s.membership === 'joined' && !lookedUp.has(s.id)) {
		lookedUp.add(s.id);
		lookups.push(s.id);
		void lookUp();
	}
	return s;
}

async function lookUp() {
	if (lookingUp) return;
	lookingUp = true;
	try {
		while (lookups.length) {
			const id = lookups.shift()!;
			const found = await lastMessage(id).catch(() => undefined);
			if (!found) continue;
			serially(() => {
				const s = summaries.get(id);
				if (!s?.latest?.update || s.lastMessage) return;
				const next = { ...s, lastMessage: found };
				summaries.set(id, next);
				emitDelta('rooms', { kind: 'delta', ops: [], rooms: [next], loaded } satisfies RoomsEvent);
				snapshot();
			});
		}
	} finally {
		lookingUp = false;
	}
}

/** Rooms open in a timeline: their sync subscription belongs to the timeline, not the backfill. */
export const openRooms = new Set<string>();

// Subscribing a room makes the next sync carry its recent messages, and makes the SDK work out
// its latest one. Do it in batches, then drop the subscriptions nobody's using.
async function backfill() {
	if (backfilling || !backfills.length || !ctx.roomList) return;
	backfilling = 1;
	try {
		while (backfills.length) {
			const batch = backfills.splice(0, 10);
			await ctx.roomList.setRoomSubscriptions(batch).catch(() => {});
			for (let i = 0; i < 20 && batch.some((id) => !summaries.get(id)?.latest); i++) await new Promise((r) => setTimeout(r, 500));
			try {
				ctx.roomList.removeRoomSubscriptions(batch.filter((id) => !openRooms.has(id)));
			} catch {}
		}
	} finally {
		backfilling = 0;
	}
}

/** The ignore list changed: the SDK is about to refill every room, so look again for each. */
export function rememberLatestAgain() {
	backfilled.clear();
	lookedUp.clear();
}

function applyOps(list: string[], ops: ListOp[]): string[] {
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

function snapshot() {
	setSnapshot('rooms', {
		kind: 'snapshot',
		order,
		rooms: order.map((id) => summaries.get(id)).filter((s): s is RoomSummary => !!s),
		loaded
	} satisfies RoomsEvent);
}

/** Refresh one room's summary out of band (e.g. after a tag change). */
function refreshRoom(roomId: string) {
	const room = rooms.get(roomId);
	if (!room) return;
	serially(async () => {
		const s = settle(await summarize(room));
		summaries.set(s.id, s);
		noticeSummary(s, loaded);
		emitDelta('rooms', { kind: 'delta', ops: [], rooms: [s], loaded } satisfies RoomsEvent);
		snapshot();
	});
}

whenReady(async () => {
	const service = ctx.roomList!;
	const list = await service.allRooms();
	let controller: ReturnType<ReturnType<typeof list.entriesWithDynamicAdapters>['controller']> | undefined;
	let max: number | undefined;
	let pages = 1;

	const onLoading = (s: RoomListLoadingState) => {
		if (RoomListLoadingState.Loaded.instanceOf(s)) {
			max = s.inner.maximumNumberOfRooms;
			// Load every room: the UI filters by space client-side.
			while (controller && max !== undefined && pages * PAGE < max) {
				controller.addOnePage();
				pages++;
			}
			loadingDone = true;
			serially(announceLoaded);
		}
	};
	const loading = list.loadingState({ onUpdate: onLoading });
	handles.push(loading.stateStream);

	const entries = list.entriesWithDynamicAdapters(PAGE, { onUpdate: apply });
	// The entries stream borrows the room list that `entries` keeps alive, while the task reading
	// it is kept alive by its own handle. Should the garbage collector free these wrappers, the
	// room list goes and the task reads freed memory: the SDK's heap is corrupted and it dies
	// ("memory access out of bounds"). So they're held by something that's used, the stopping
	// below: a variable that's only ever written is removed by the minifier, and that's how
	// this once shipped.
	const held: unknown[] = [list, entries, loading];
	handles.push(entries.entriesStream(), { cancel: () => (held.length = 0) } as unknown as TaskHandleInterface);
	controller = entries.controller();
	controller.setFilter(
		new RoomListEntriesDynamicFilterKind.All({
			filters: [new RoomListEntriesDynamicFilterKind.NonLeft(), new RoomListEntriesDynamicFilterKind.DeduplicateVersions()]
		})
	);
	onLoading(loading.state);
});

whenStopped(() => {
	for (const h of handles) h.cancel();
	handles = [];
	rooms.clear();
	summaries.clear();
	lookedUp.clear();
	lookups.length = 0;
	order = [];
	loaded = false;
	loadingDone = false;
	entriesSeen = false;
	setSnapshot('rooms', { kind: 'snapshot', order: [], rooms: [], loaded: false } satisfies RoomsEvent);
});

// ---------------------------------------------------------------------------------------------
// Room actions
// ---------------------------------------------------------------------------------------------

handle('joinRoom', async (args: { idOrAlias: string; via?: string[] }) => {
	const room = await requireClient().joinRoomByIdOrAlias(args.idOrAlias, args.via ?? []);
	rooms.set(room.id(), room);
	return room.id();
});
handle('leaveRoom', (roomId: string) => getRoom(roomId).leave());
// Rooms you've left (or were removed or banned from), which the room list leaves out.
handle('leftRooms', async () =>
	requireClient()
		.rooms()
		.filter((r) => r.membership() === SdkMembership.Left || r.membership() === SdkMembership.Banned)
		.map((r) => ({ id: r.id(), name: r.displayName() ?? r.rawName() ?? r.id(), avatarUrl: r.avatarUrl(), isSpace: r.isSpace(), banned: r.membership() === SdkMembership.Banned }))
);
handle('forgetRoom', (roomId: string) => getRoom(roomId).forget());
handle('enableEncryption', (roomId: string) => getRoom(roomId).enableEncryption());
handle('rejectInvite', (roomId: string) => getRoom(roomId).leave());
handle('setFavourite', async (a: { roomId: string; favourite: boolean }) => {
	await getRoom(a.roomId).setIsFavourite(a.favourite, undefined);
	refreshRoom(a.roomId);
});
handle('setLowPriority', async (a: { roomId: string; lowPriority: boolean }) => {
	await getRoom(a.roomId).setIsLowPriority(a.lowPriority, undefined);
	refreshRoom(a.roomId);
});
handle('setMarkedUnread', (a: { roomId: string; unread: boolean }) => getRoom(a.roomId).setUnreadFlag(a.unread));
handle('setNotificationMode', async (a: { roomId: string; mode: NotificationMode | 'default' }) => {
	const settings = await requireClient().getNotificationSettings();
	if (a.mode === 'default') {
		const room = getRoom(a.roomId);
		const info = await room.roomInfo();
		await settings.restoreDefaultRoomNotificationMode(a.roomId);
		void info;
	} else {
		const mode = { all: RoomNotificationMode.AllMessages, mentions: RoomNotificationMode.MentionsAndKeywordsOnly, mute: RoomNotificationMode.Mute }[a.mode];
		await settings.setRoomNotificationMode(a.roomId, mode);
	}
	refreshRoom(a.roomId);
});
handle('setRoomName', (a: { roomId: string; name: string }) => getRoom(a.roomId).setName(a.name));
handle('setRoomTopic', (a: { roomId: string; topic: string }) => getRoom(a.roomId).setTopic(a.topic));
handle('invite', (a: { roomId: string; userId: string }) => getRoom(a.roomId).inviteUserById(a.userId));
handle('kick', (a: { roomId: string; userId: string; reason?: string }) => getRoom(a.roomId).kickUser(a.userId, a.reason));
handle('ban', (a: { roomId: string; userId: string; reason?: string }) => getRoom(a.roomId).banUser(a.userId, a.reason));
handle('permalink', (a: { roomId: string; eventId?: string }) => {
	const room = getRoom(a.roomId);
	return a.eventId ? room.matrixToEventPermalink(a.eventId) : room.matrixToPermalink();
});
