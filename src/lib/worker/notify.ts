// Desktop notifications. A room's notification count going up (the server's or the SDK's
// push-rule evaluation) means a new message worth a notification. One tab shows it: the one
// focused most recently, and not if it's looking at that room right now.
//
// Also the notification settings: default modes, mention, invite and call rules (the SDK's
// NotificationSettings) and keywords (content push rules, through the API).

import type { NotificationSettingsState, RoomSummary } from '#lib/protocol.ts';
import { emit, handle, type Peer } from './hub';
import { cs } from './api';
import { requireClient, whenStopped } from './session';
import { RoomNotificationMode, type NotificationSettingsLike } from './sdk';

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

// ---- settings ----------------------------------------------------------------------------------

let settings: NotificationSettingsLike | undefined;
const get = async () => (settings ??= await requireClient().getNotificationSettings());
whenStopped(() => (settings = undefined));

const modes = { all: RoomNotificationMode.AllMessages, mentions: RoomNotificationMode.MentionsAndKeywordsOnly, mute: RoomNotificationMode.Mute } as const;
const modeName = (m: RoomNotificationMode) => (m === RoomNotificationMode.AllMessages ? 'all' : m === RoomNotificationMode.Mute ? 'mute' : 'mentions');

handle('notificationSettings', async (): Promise<NotificationSettingsState> => {
	const n = await get();
	const rules = await cs<{ global: { content?: { rule_id: string; pattern?: string; default?: boolean }[] } }>('GET', '/_matrix/client/v3/pushrules/');
	return {
		groups: modeName(await n.getDefaultRoomNotificationMode(false, false)),
		dms: modeName(await n.getDefaultRoomNotificationMode(false, true)),
		userMention: await n.isUserMentionEnabled(),
		roomMention: await n.isRoomMentionEnabled(),
		invites: await n.isInviteForMeEnabled(),
		calls: await n.isCallEnabled(),
		keywords: (rules.global.content ?? []).filter((r) => !r.default && r.pattern).map((r) => r.pattern!)
	};
});

handle('setNotificationSetting', async (a: { key: keyof NotificationSettingsState; value: unknown }) => {
	const n = await get();
	switch (a.key) {
		case 'groups':
		case 'dms': {
			const mode = modes[a.value as keyof typeof modes];
			const oneToOne = a.key === 'dms';
			// The same default for encrypted and unencrypted rooms.
			await n.setDefaultRoomNotificationMode(false, oneToOne, mode);
			await n.setDefaultRoomNotificationMode(true, oneToOne, mode);
			break;
		}
		case 'userMention':
			return n.setUserMentionEnabled(!!a.value);
		case 'roomMention':
			return n.setRoomMentionEnabled(!!a.value);
		case 'invites':
			return n.setInviteForMeEnabled(!!a.value);
		case 'calls':
			return n.setCallEnabled(!!a.value);
	}
});

handle('setKeyword', async (a: { keyword: string; on: boolean }) => {
	const path = `/_matrix/client/v3/pushrules/global/content/${encodeURIComponent(a.keyword)}`;
	if (!a.on) return cs('DELETE', path);
	await cs('PUT', path, { pattern: a.keyword, actions: ['notify', { set_tweak: 'sound', value: 'default' }, { set_tweak: 'highlight' }] });
});
