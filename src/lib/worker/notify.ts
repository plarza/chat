// Desktop notifications. A room's notification count going up (the engine's push-rule
// evaluation, or the server's) means a new message worth a notification. One tab shows it: the
// one focused most recently, and not if it's looking at that room right now. The settings
// themselves are the engine's (rooms.ts passes them on).

import type { RoomSummary } from '#lib/protocol.ts';
import { emit, handle, type Peer } from './hub';
import { whenStopped } from './session';

const seen = new Map<string, { notifications: number; membership: string }>();
let focus: { tabId: string; focused: boolean; roomId?: string; at: number } | undefined;

handle('tabFocus', (a: { focused: boolean; roomId?: string }, peer: Peer) => {
	if (a.focused || !focus || focus.tabId === peer.tabId) focus = { tabId: peer.tabId, focused: a.focused, roomId: a.roomId, at: Date.now() };
});

/** Called with every fresh room summary, once the room list has loaded. */
export function noticeSummary(s: RoomSummary, loaded: boolean) {
	const before = seen.get(s.id);
	seen.set(s.id, { notifications: s.unread.notifications, membership: s.membership });
	if (!loaded || !before || s.isSpace) return;
	const invited = s.membership === 'invited' && before.membership !== 'invited';
	const more = s.membership === 'joined' && s.unread.notifications > before.notifications && !s.latest?.isOwn;
	if (!invited && !more) return;
	if (focus?.focused && focus.roomId === s.id) return;
	const sender = s.latest?.senderName ?? s.latest?.senderId?.replace(/^@/, '').split(':')[0];
	emit(
		'notify',
		{
			tab: focus?.tabId,
			roomId: s.id,
			title: invited ? `Invite to ${s.name}` : s.isDm ? (sender ?? s.name) : s.name,
			body: invited ? (s.inviterName ?? s.inviterId ?? '') : s.isDm || !sender ? (s.latest?.text ?? '') : `${sender}: ${s.latest?.text ?? ''}`,
			icon: s.avatarUrl,
			mention: s.unread.mentions > 0
		},
		{ snapshot: false }
	);
}

whenStopped(() => seen.clear());
