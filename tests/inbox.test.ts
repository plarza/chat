import { expect, test } from 'bun:test';
import { adjacent, inboxGroups, lines } from '../src/lib/client/inbox';
import type { RoomSummary } from '../src/lib/protocol';

function room(id: string, flags: Partial<RoomSummary> = {}): RoomSummary {
	return {
		id,
		name: id,
		membership: 'joined',
		unread: { marked: false, messages: 0, notifications: 0, mentions: 0 },
		...flags
	} as RoomSummary;
}

test('shortcuts use the active group order including offscreen unreads and collapsed sections', () => {
	const unread = { marked: true, messages: 0, notifications: 0, mentions: 0 };
	const groups = inboxGroups(
		[
			room('regular'),
			room('muted', { unread, notificationMode: 'mute' }),
			room('low', { unread, isLowPriority: true }),
			room('pin', { isFavourite: true })
		],
		[room('invite', { membership: 'invited' })],
		''
	);
	const order = lines(groups, {});
	expect(adjacent(order, 'pin', true, true)?.room.id).toBe('low');
	expect(adjacent(order, 'low', false, true)?.room.id).toBe('invite');
	expect(adjacent(order, 'invite', false, true)).toBeUndefined();
	expect(adjacent(lines(groups, { low: true }), 'pin', true, true)).toBeUndefined();
	// A list with no headings has nothing to fold it back out with.
	expect(lines(inboxGroups([room('one')], [], ''), { recent: true })).toHaveLength(1);
});
