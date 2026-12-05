// The room list, as the engine shows it: summaries and ops on the ordered id list (most recent
// activity first). Spaces, DMs and favourites are views the UI derives from that one list.

import { applyOps, type RoomSummary, type RoomsEvent } from '#lib/protocol.ts';
import { emitDelta, handle, setSnapshot } from './hub';
import { noticeSummary } from './notify';
import { call, route, whenStopped } from './session';

const summaries = new Map<string, RoomSummary>();
let order: string[] = [];
let loaded = false;

/** Every room the list knows, as summaries. */
export const knownRooms = () => [...summaries.values()];

function snapshot() {
	setSnapshot('rooms', {
		kind: 'snapshot',
		order,
		rooms: order.map((id) => summaries.get(id)).filter((s): s is RoomSummary => !!s),
		loaded
	} satisfies RoomsEvent);
}

route('rooms', (_topic, _kind, e: Extract<RoomsEvent, { kind: 'delta' }>) => {
	order = applyOps(order, e.ops);
	const wasLoaded = loaded;
	loaded = e.loaded;
	for (const s of e.rooms) {
		summaries.set(s.id, s);
		noticeSummary(s, wasLoaded);
	}
	emitDelta('rooms', e);
	snapshot();
});
snapshot();

whenStopped(() => {
	summaries.clear();
	order = [];
	loaded = false;
	setSnapshot('rooms', { kind: 'snapshot', order: [], rooms: [], loaded: false } satisfies RoomsEvent);
});

// ---------------------------------------------------------------------------------------------
// Room actions: the engine does them.
// ---------------------------------------------------------------------------------------------

for (const m of [
	'joinRoom',
	'leaveRoom',
	'leftRooms',
	'forgetRoom',
	'enableEncryption',
	'rejectInvite',
	'setFavourite',
	'setLowPriority',
	'setMarkedUnread',
	'setNotificationMode',
	'setRoomName',
	'setRoomTopic',
	'invite',
	'kick',
	'ban',
	'permalink',
	'createRoom',
	'dmRoom',
	'markRead',
	'permissions',
	'members',
	'searchUsers',
	'profile',
	'spaceChildren',
	'addToSpace',
	'removeFromSpace',
	'editableSpaces',
	'recentEmojis',
	'pin',
	'paginate',
	'paginateForward',
	'redact',
	'react',
	'retrySend',
	'typing',
	'pollVote',
	'eventSource',
	'forward',
	'report',
	'ignoreUser',
	'unignoreUser',
	'ignoredUsers',
	'focusEvent',
	'cancelAttachment',
	'searchMessages',
	'searchRoom',
	'cancelSearch',
	'recover',
	'enableRecovery',
	'resetRecoveryKey',
	'resetIdentity',
	'confirmIdentityReset',
	'cancelIdentityReset',
	'requestVerification',
	'acceptVerification',
	'startSas',
	'confirmQr',
	'confirmSas',
	'cancelVerification',
	'dismissVerification',
	'notificationSettings',
	'setNotificationSetting',
	'setKeyword'
] as const)
	handle(m, (a: unknown) => call(m, a));

handle('scanQr', (data: Uint8Array) => call('scanQr', [...data]));
