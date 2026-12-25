import { expect, test } from 'bun:test';
import { keyOf, timelineRows } from '../src/lib/client/timeline-rows';
import type { TEvent } from '../src/lib/protocol';

const event = (id: string, type = 'text') => ({
	kind: 'event', id, eventId: id, ts: 1, senderId: 'a', content: { type, body: id }
} as TEvent);
const options = { showDeleted: true, showUpdates: true };

test('an append preserves stable rows and moves only the previous tail avatar', () => {
	const project = timelineRows();
	const history = Array.from({ length: 3000 }, (_, i) => event(String(i)));
	const before = project(history, options);
	const after = project([...history, event('new')], options);
	expect(before.filter((row, i) => row === after[i])).toHaveLength(2999);
	expect(after.at(-2)).toMatchObject({ tail: false, grouped: true });
	expect(after.at(-1)).toMatchObject({ tail: true, grouped: true });
});

test('the unread marker splits a notice run and hidden days do not leave a divider', () => {
	const project = timelineRows();
	const rows = project([
		{ kind: 'day', id: 'empty', ts: 0 }, event('gone', 'redacted'),
		{ kind: 'day', id: 'today', ts: 1 }, event('read', 'notice'),
		event('1', 'notice'), event('2', 'notice'), event('3', 'notice'), event('text')
	], { ...options, showDeleted: false, fullyRead: 'read' });
	expect(rows.map((r) => 'run' in r ? r.id : r.item.id)).toEqual(['today', 'read', 'read-marker', 'run:1', 'text']);
});

test('a synced marker on a folded reaction survives filtering and pagination', () => {
	const rows = timelineRows()([
		event('old'), event('read'), { kind: 'readMarker', id: 'read' }, event('new')
	], { ...options, fullyRead: 'reaction' });
	expect(rows.map(keyOf)).toEqual(['old', 'read', 'read-marker', 'new']);
});
