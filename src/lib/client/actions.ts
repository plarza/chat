// Things that can't be undone (or not easily), each behind a confirmation. Every place that
// offers one of these calls it from here, so they all ask the same way.

import { confirm, toast } from '#ui';
import { sdk } from './bridge.ts';
import { people } from './people.svelte.ts';
import { account, crypto, rooms, shortName } from './state.svelte.ts';

const fail = (e: unknown) => toast((e as Error).message, { tone: 'danger' });
const nameOf = (userId: string, roomId?: string) => people.member(roomId, userId)?.displayName ?? shortName(userId);

export async function leaveRoom(roomId: string, onLeft?: () => void) {
	const r = rooms.get(roomId) ?? rooms.space(roomId);
	const name = r?.name ?? 'this room';
	const isSpace = !!rooms.space(roomId);
	const isDm = !!rooms.get(roomId)?.isDm;
	const ok = await confirm(
		isDm
			? { danger: true, title: `Close your conversation with ${name}?`, body: 'You’ll leave it. You can start a new one any time.', action: 'Close' }
			: isSpace
				? { danger: true, title: `Leave ${name}?`, body: 'You’ll stay in its rooms; leave them separately if you want.', action: 'Leave' }
				: {
						danger: true,
						title: `Leave ${name}?`,
						body: rooms.get(roomId)?.isPublic ? 'You can rejoin it from Explore.' : 'You’ll need a new invite to come back.',
						action: 'Leave'
					}
	);
	if (!ok) return;
	await sdk.leaveRoom(roomId).then(onLeft, fail);
}

export async function declineInvite(roomId: string) {
	const name = rooms.get(roomId)?.name ?? 'this room';
	if (await confirm({ danger: true, title: `Decline the invite to ${name}?`, body: 'You’ll need a new invite to join.', action: 'Decline' })) await sdk.rejectInvite(roomId).catch(fail);
}

export async function deleteMessage(a: { roomId: string; threadRoot?: string; itemId: string }) {
	if (await confirm({ danger: true, title: 'Delete message?', body: 'It’s removed for everyone.', action: 'Delete' })) await sdk.redact(a).catch(fail);
}

export async function removeMember(roomId: string, userId: string) {
	const name = nameOf(userId, roomId);
	if (await confirm({ danger: true, title: `Remove ${name}?`, body: 'They can come back if the room lets them.', action: 'Remove' })) await sdk.kick({ roomId, userId }).catch(fail);
}

export async function banMember(roomId: string, userId: string) {
	const name = nameOf(userId, roomId);
	if (await confirm({ danger: true, title: `Ban ${name}?`, body: 'They’re removed and can’t come back until unbanned.', action: 'Ban' })) await sdk.ban({ roomId, userId }).catch(fail);
}

export async function ignoreUser(userId: string, roomId?: string) {
	const name = nameOf(userId, roomId);
	const as = account.revision;
	const ok = await confirm({ danger: true,
		title: `Ignore ${name}?`,
		body: 'Their messages and invites are hidden from you. Undo it from their profile, or in Settings › Security.',
		action: 'Ignore'
	});
	if (!ok) return;
	try {
		await people.setIgnored(userId, true);
		toast(`Ignored ${name}`, { undo: () => void (as === account.revision && people.setIgnored(userId, false).catch(fail)) });
	} catch (e) {
		fail(e);
	}
}

export async function unignoreUser(userId: string, roomId?: string) {
	await people.setIgnored(userId, false).then(() => toast(`Stopped ignoring ${nameOf(userId, roomId)}`), fail);
}

export async function signOut() {
	const backedUp = crypto.value.recovery === 'enabled';
	const ok = await confirm({ danger: true,
		title: 'Sign out?',
		body: backedUp ? 'Your encrypted messages are backed up, so you can read them when you sign back in.' : 'Key backup isn’t set up: you’ll lose access to your encrypted messages. Set it up in Settings › Security first.',
		action: 'Sign out'
	});
	if (ok) await sdk.logout().catch(fail);
}

export function forgetRoom(name: string) {
	return confirm({ danger: true, title: `Forget ${name}?`, body: 'It’s removed from your left rooms, and its history from this device.', action: 'Forget' });
}

export function signOutSessions(count: number) {
	return confirm({ danger: true,
		title: count === 1 ? 'Sign out this session?' : `Sign out ${count} sessions?`,
		body: 'They’ll need to sign in again, and verify to read encrypted messages.',
		action: 'Sign out'
	});
}
