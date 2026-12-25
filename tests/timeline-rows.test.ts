import { expect, test } from 'bun:test';
import { joined, keyOf, timelineRows } from '../src/lib/client/timeline-rows';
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

test('photos sent together are one row, and a caption, a reply or a minute between starts another', () => {
	const photo = (id: string, ts: number, more: object = {}) => ({ ...event(id), ts, reactions: [], readBy: [], content: { type: 'media', kind: 'image', filename: id, media: { source: id } }, ...more }) as unknown as TEvent;
	const project = timelineRows();
	const items = [photo('a', 0), photo('b', 1000), photo('c', 2000), photo('d', 90_000), photo('e', 91_000, { replyTo: { eventId: 'a' } })];
	const rows = project(items, options);
	expect(rows.map((r) => ('photos' in r ? (r.photos?.map((p) => p.id) ?? [keyOf(r)]) : []))).toEqual([['a', 'b', 'c'], ['d'], ['e']]);
	expect(project([...items], options)[0]).toBe(rows[0]);
	const like = (mine: boolean) => ({ key: '👍', count: 1, mine, senders: [mine ? 'me' : 'a'] });
	expect(joined([photo('a', 0, { reactions: [like(false)] }), photo('b', 1, { reactions: [like(true)] })]).reactions).toEqual([{ key: '👍', count: 2, mine: true, senders: ['a', 'me'] }]);
});
