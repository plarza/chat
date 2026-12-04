// Spaces, members, typing, people and media.

import type { Member, RoomPermissions, Space, SpaceChild } from '#lib/protocol.ts';
import { emit, errorMessage, handle, topicStarter } from './hub';
import { getRoom } from './rooms';
import { ctx, requireClient, whenReady, whenStopped } from './session';
import {
	MediaSource,
	MembershipState_Tags,
	Membership,
	MessageLikeEventType,
	PowerLevel_Tags,
	RoomMemberRole,
	StateEventType,
	type SpaceFilter,
	type SpaceRoom,
	type SpaceServiceInterface,
	type TaskHandleInterface
} from './sdk';

// ---------------------------------------------------------------------------------------------
// Spaces: the rail. SpaceService's filters give every joined space with all its descendants,
// which is exactly what's needed to show a space's rooms from the one room list.
// ---------------------------------------------------------------------------------------------

let spaceService: SpaceServiceInterface | undefined;
let spaceHandles: TaskHandleInterface[] = [];
let filters: SpaceFilter[] = [];

function toSpace(f: SpaceFilter): Space {
	const r = f.spaceRoom;
	return {
		id: r.roomId,
		name: r.displayName,
		avatarUrl: r.avatarUrl,
		topic: r.topic,
		level: f.level,
		descendants: f.descendants,
		memberCount: Number(r.numJoinedMembers)
	};
}

function applyVecDiff<T>(list: T[], diffs: { tag: string; inner?: any }[]): T[] {
	let out = list.slice();
	for (const d of diffs) {
		const i = d.inner;
		switch (d.tag) {
			case 'Append': out.push(...i.values); break;
			case 'Clear': out = []; break;
			case 'PushFront': out.unshift(i.value); break;
			case 'PushBack': out.push(i.value); break;
			case 'PopFront': out.shift(); break;
			case 'PopBack': out.pop(); break;
			case 'Insert': out.splice(i.index, 0, i.value); break;
			case 'Set': out[i.index] = i.value; break;
			case 'Remove': out.splice(i.index, 1); break;
			case 'Truncate': out.length = Math.min(out.length, i.length); break;
			case 'Reset': out = i.values.slice(); break;
		}
	}
	return out;
}

whenReady(async (client) => {
	spaceService = await client.spaceService();
	filters = await spaceService.spaceFilters();
	emit('spaces', filters.map(toSpace));
	spaceHandles.push(
		await spaceService.subscribeToSpaceFilters({
			onUpdate(updates) {
				filters = applyVecDiff(filters, updates as never);
				emit('spaces', filters.map(toSpace));
			}
		})
	);
});

whenStopped(() => {
	for (const h of spaceHandles) h.cancel();
	spaceHandles = [];
	spaceService = undefined;
	filters = [];
	emit('spaces', []);
});

handle('spaceChildren', async (spaceId: string): Promise<SpaceChild[]> => {
	if (!spaceService) throw new Error('Not ready');
	const list = await spaceService.spaceRoomList(spaceId);
	let rooms: SpaceRoom[] = await list.rooms();
	// Page through the hierarchy (bounded).
	for (let i = 0; i < 5; i++) {
		try {
			await list.paginate();
		} catch {
			break;
		}
		const next = await list.rooms();
		if (next.length === rooms.length) break;
		rooms = next;
	}
	return rooms.map((r) => ({
		id: r.roomId,
		name: r.displayName,
		avatarUrl: r.avatarUrl,
		topic: r.topic,
		isSpace: String(r.roomType?.tag ?? r.roomType) === 'Space',
		memberCount: Number(r.numJoinedMembers),
		joined: r.state === Membership.Joined,
		via: r.via
	}));
});

/** Puts a room in a space; `move` takes it out of the other spaces it was in first. */
handle('addToSpace', async (a: { roomId: string; spaceId: string; move?: boolean }) => {
	if (!spaceService) throw new Error('Not ready');
	if (a.move) {
		for (const parent of await spaceService.joinedParentIdsOfChild(a.roomId)) {
			if (parent !== a.spaceId) await spaceService.removeChildFromSpace(a.roomId, parent);
		}
	}
	await spaceService.addChildToSpace(a.roomId, a.spaceId);
});

handle('removeFromSpace', async (a: { roomId: string; spaceId: string }) => {
	if (!spaceService) throw new Error('Not ready');
	await spaceService.removeChildFromSpace(a.roomId, a.spaceId);
});

/** The spaces you can put rooms in. */
handle('editableSpaces', async () => {
	if (!spaceService) throw new Error('Not ready');
	return (await spaceService.editableSpaces()).map((r) => r.roomId);
});

// ---------------------------------------------------------------------------------------------
// Typing
// ---------------------------------------------------------------------------------------------

topicStarter('typing', (topic, roomId) => {
	const room = getRoom(roomId);
	const me = ctx.userId;
	emit(topic, []);
	const h = room.subscribeToTypingNotifications({
		call(ids: string[]) {
			emit(topic, ids.filter((id) => id !== me));
		}
	});
	return () => h.cancel();
});

// ---------------------------------------------------------------------------------------------
// Members and permissions
// ---------------------------------------------------------------------------------------------

const membership = (tag: string): Member['membership'] =>
	(({ Join: 'join', Invite: 'invite', Leave: 'leave', Ban: 'ban', Knock: 'knock' }) as Record<string, Member['membership']>)[tag] ?? 'leave';

handle('members', async (roomId: string): Promise<Member[]> => {
	const room = getRoom(roomId);
	const it = await room.members();
	const out: Member[] = [];
	for (;;) {
		const chunk = it.nextChunk(1000);
		if (!chunk) break;
		for (const m of chunk) {
			const pl = m.powerLevel.tag === PowerLevel_Tags.Infinite ? Infinity : Number(m.powerLevel.inner.value);
			const role = m.suggestedRoleForPowerLevel;
			out.push({
				userId: m.userId,
				displayName: m.displayName,
				avatarUrl: m.avatarUrl,
				membership: membership(m.membership.tag ?? MembershipState_Tags.Leave),
				powerLevel: pl === Infinity ? 1000 : pl,
				role:
					role === RoomMemberRole.Administrator || role === RoomMemberRole.Creator
						? 'admin'
						: role === RoomMemberRole.Moderator
							? 'moderator'
							: 'user',
				ambiguous: m.isNameAmbiguous
			});
		}
	}
	return out;
});

handle('permissions', async (roomId: string): Promise<RoomPermissions> => {
	const pl = await getRoom(roomId).getPowerLevels();
	return {
		canSend: pl.canOwnUserSendMessage(new MessageLikeEventType.RoomMessage()),
		canRedactOther: pl.canOwnUserRedactOther(),
		canInvite: pl.canOwnUserInvite(),
		canKick: pl.canOwnUserKick(),
		canBan: pl.canOwnUserBan(),
		canPin: pl.canOwnUserPinUnpin(),
		canStartCall: pl.canOwnUserSendState(new StateEventType.CallMember()),
		canChangeName: pl.canOwnUserSendState(new StateEventType.RoomName()),
		canChangeTopic: pl.canOwnUserSendState(new StateEventType.RoomTopic())
	};
});

// ---------------------------------------------------------------------------------------------
// People
// ---------------------------------------------------------------------------------------------

handle('searchUsers', async (a: { term: string; limit: number }) => {
	const r = await requireClient().searchUsers(a.term, BigInt(a.limit));
	return r.results.map((u) => ({ userId: u.userId, displayName: u.displayName, avatarUrl: u.avatarUrl }));
});

handle('profile', async (userId: string) => {
	const p = await requireClient().getProfile(userId);
	return { userId: p.userId, displayName: p.displayName, avatarUrl: p.avatarUrl };
});

handle('dmRoom', (userId: string) => requireClient().getDmRoom(userId)?.id());

handle('createRoom', async (a: { name?: string; topic?: string; isPublic: boolean; encrypted: boolean; invite: string[]; isDm: boolean; isSpace?: boolean; spaceId?: string }) => {
	const { RoomPreset, RoomVisibility } = await import('./sdk');
	const id = await requireClient().createRoom({
		name: a.name,
		topic: a.topic,
		isEncrypted: a.encrypted,
		isDirect: a.isDm,
		visibility: a.isPublic ? new RoomVisibility.Public() : new RoomVisibility.Private(),
		preset: a.isPublic ? RoomPreset.PublicChat : a.isDm ? RoomPreset.TrustedPrivateChat : RoomPreset.PrivateChat,
		invite: a.invite,
		avatar: undefined,
		powerLevelContentOverride: undefined,
		joinRuleOverride: undefined,
		historyVisibilityOverride: undefined,
		canonicalAlias: undefined,
		isSpace: !!a.isSpace
	} as never);
	// The room exists locally only once the server's sync echoes it back.
	await requireClient().awaitRoomRemoteEcho(id);
	if (a.spaceId) {
		try {
			await spaceService?.addChildToSpace(id, a.spaceId);
		} catch (e) {
			console.warn('[rooms] adding to space failed', e);
		}
	}
	return id;
});

// ---------------------------------------------------------------------------------------------
// Media: authenticated, and decrypted by the SDK. The UI turns the bytes into blob URLs.
// ---------------------------------------------------------------------------------------------

const asBuffer = (bytes: ArrayBuffer | Uint8Array): ArrayBuffer =>
	bytes instanceof ArrayBuffer ? bytes : (bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength) as ArrayBuffer);

/**
 * A server sheds load rather than queue it: vmhs makes at most sixteen thumbnails at once and
 * answers the rest 503 (busy), as a screen of avatars asks for more. Those are asked again, a
 * little later each time, rather than left as initials.
 */
async function patiently<T>(get: () => Promise<T>): Promise<T> {
	for (let attempt = 0; ; attempt++) {
		try {
			return await get();
		} catch (e) {
			if (attempt >= 5 || !/busy|retry later|M_LIMIT_EXCEEDED|\b(429|503)\b/i.test(errorMessage(e))) throw e;
			await new Promise((r) => setTimeout(r, 300 * 2 ** attempt + Math.random() * 300));
		}
	}
}

handle('media', async (a: { source: string; width?: number; height?: number; animated?: boolean }) => {
	const client = requireClient();
	const source = MediaSource.fromJson(a.source);
	const bytes = await patiently(() =>
		a.width && a.height
			? client.getMediaThumbnail(source, BigInt(Math.round(a.width)), BigInt(Math.round(a.height)), a.animated ?? false)
			: client.getMediaContent(source)
	);
	return { data: asBuffer(bytes as never) };
});

handle('mxcThumbnail', async (a: { mxc: string; size: number }) => {
	const client = requireClient();
	const source = MediaSource.fromUrl(a.mxc);
	const s = BigInt(Math.round(a.size));
	const bytes = await patiently(() => client.getMediaThumbnail(source, s, s, false));
	return { data: asBuffer(bytes as never) };
});
