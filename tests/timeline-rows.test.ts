import { expect, test } from 'bun:test';
import { Viewport, keyOf } from '../src/lib/client/viewport';
import { timelineRows } from '../src/lib/client/timeline-rows';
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

test('the viewport preserves variable heights, including pinned rows far apart', () => {
	const rows = timelineRows()(Array.from({ length: 10_000 }, (_, i) => event(String(i))), options);
	const heights = new WeakMap(rows.map((row, i) => [row, i % 2 ? 25 : 75]));
	const view = new Viewport(rows, heights);
	expect(view.count).toBe(10_000);
	const anchor = view.anchor(250_009);
	expect(anchor).toEqual({ id: '5000', offset: -9 });
	const { slots, below } = view.window(anchor, 600, ['7', '9998', '7', 'deleted']);
	const ids = slots.map((s) => keyOf(s.row));
	expect(ids[0]).toBe('7');
	expect(ids.at(-1)).toBe('9998');
	expect(ids).toContain('5000');
	expect(slots.length).toBeLessThan(50);
	expect(new Set(ids).size).toBe(ids.length);
	expect(slots.reduce((sum, s) => sum + s.gap + heights.get(s.row)!, below)).toBe(500_000);
	const before = rows.slice(2500);
	const short = new Viewport(before, heights);
	expect(short.anchor(125_009)).toEqual(anchor);
	expect(short.window(anchor, 600, []).slots.map((s) => keyOf(s.row))).toEqual(ids.slice(1, -1));
});

test('empty, fully measured and deleted anchors select a valid window', () => {
	const empty = new Viewport([], new WeakMap());
	expect(empty.anchor(0)).toBeUndefined();
	expect(empty.window(undefined, 500, [])).toEqual({ slots: [], below: 0 });
	const rows = timelineRows()(Array.from({ length: 800 }, (_, i) => event(String(i))), options);
	const view = new Viewport(rows, new WeakMap());
	for (const a of [undefined, { id: 'deleted', offset: -20 }]) {
		const { slots, below } = view.window(a, 500, []);
		expect(keyOf(slots.at(-1)!.row)).toBe('799');
		expect(below).toBe(0);
	}
});
