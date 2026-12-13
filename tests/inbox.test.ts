import { expect, test } from 'bun:test';
import { adjacent, arrange, inboxGroups, pitch, visibleRows } from '../src/lib/client/inbox';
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

test('a long list mounts a bounded window and keeps focus across jumps', () => {
	const rooms = Array.from({ length: 10000 }, (_, i) => room(String(i)));
	const list = arrange(inboxGroups(rooms, [], ''), {});
	const section = list.sections[0];
	expect(section.height).toBe(pitch * 10000 - 2);
	for (const index of [0, 537, 5000, 9999]) {
		const visible = visibleRows(section, list.order[index].top, 900, '16');
		expect(visible.length).toBeLessThan(54);
		expect(visible).toContain(index);
		expect(visible).toContain(15);
		expect(visible).toContain(16);
		expect(visible).toContain(17);
		expect(new Set(visible).size).toEqual(visible.length);
	}
});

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
	const { order } = arrange(groups, {});
	expect(adjacent(order, 'pin', true, true)?.room.id).toBe('low');
	expect(adjacent(order, 'low', false, true)?.room.id).toBe('invite');
	expect(adjacent(order, 'invite', false, true)).toBeUndefined();
	expect(adjacent(arrange(groups, { low: true }).order, 'pin', true, true)).toBeUndefined();
	expect(arrange(inboxGroups([room('one')], [], ''), { recent: true }).order).toHaveLength(1);
});
