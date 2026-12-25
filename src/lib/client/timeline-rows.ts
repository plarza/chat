import type { TEvent, TItem } from '#lib/protocol.ts';

type MessageRow = { item: TItem; grouped: boolean; tail: boolean; gap?: boolean; at?: number };
export type Row = MessageRow | { run: TEvent[]; id: string };
export const keyOf = (row: Row) => ('run' in row ? row.id : row.item.id);
type Options = { reveal?: string; fullyRead?: string; threadRoot?: string; showDeleted: boolean; showUpdates: boolean };

const isMessage = (e: TEvent) => e.content.type !== 'notice' && e.content.type !== 'call';
const marker: MessageRow = { item: { kind: 'readMarker', id: 'read-marker' }, grouped: false, tail: true };

/** A view keeps row identity across diffs. A changed neighbour only invalidates the row if
 * grouping, time or the position of its avatar changes. Old pages can be garbage collected. */
export function timelineRows() {
	const cache = new WeakMap<TItem, MessageRow>();
	function row(item: TItem, grouped = false, tail = true, gap?: boolean, at?: number) {
		const old = cache.get(item);
		if (old && old.grouped === grouped && old.tail === tail && old.gap === gap && old.at === at) return old;
		const next = { item, grouped, tail, gap, at };
		cache.set(item, next);
		return next;
	}

	return (source: readonly TItem[], opts: Options): Row[] => {
		const items: TItem[] = [];
		let day: TItem | undefined;
		let readAt = -1;
		let unread = false;
		for (const item of source) {
			if (item.kind === 'readMarker') {
				// Cold starts can receive account data after the first snapshot.
				// A marker on a folded event belongs to the preceding visible row.
				if (!opts.fullyRead || readAt < 0) readAt = items.length - 1;
				continue;
			}
			if (item.kind === 'day') {
				day = item;
				continue;
			}
			if (item.kind === 'event') {
				const c = item.content;
				if (!(opts.reveal && item.eventId === opts.reveal) && !item.thread && !(opts.threadRoot && item.eventId === opts.threadRoot)) {
					if (c.type === 'redacted' && !opts.showDeleted) continue;
					if (c.type === 'notice' && c.update && !opts.showUpdates) continue;
				}
				if (day) items.push(day);
				day = undefined;
				if (opts.fullyRead && item.eventId === opts.fullyRead) readAt = items.length;
				else if (readAt >= 0 && !item.isOwn && isMessage(item)) unread = true;
			}
			items.push(item);
		}

		const divider = unread ? readAt + 1 : -1;
		function grouped(i: number) {
			const prev = items[i - 1], item = items[i];
			return i !== divider && prev?.kind === 'event' && item?.kind === 'event' && prev.senderId === item.senderId &&
				item.ts - prev.ts < 7 * 60_000 && !item.replyTo && isMessage(prev) && isMessage(item);
		}
		const out: Row[] = [];
		let lastTs = 0;
		for (let i = 0; i < items.length; i++) {
			if (i === divider) out.push(marker);
			const item = items[i];
			if (item.kind !== 'event') {
				const next = items[i + 1];
				out.push(row(item, false, true, undefined, next?.kind === 'event' ? next.ts : undefined));
				continue;
			}
			if (item.content.type === 'notice' && !(opts.reveal && item.eventId === opts.reveal)) {
				let end = i + 1;
				while (end < items.length && end !== divider) {
					const next = items[end];
					if (next.kind !== 'event' || next.content.type !== 'notice' || (opts.reveal && next.eventId === opts.reveal)) break;
					end++;
				}
				if (end - i >= 3) {
					out.push({ run: items.slice(i, end) as TEvent[], id: `run:${item.id}` });
					lastTs = (items[end - 1] as TEvent).ts;
					i = end - 1;
					continue;
				}
			}
			out.push(row(item, grouped(i), !grouped(i + 1), items[i - 1]?.kind !== 'day' && item.ts - lastTs >= 15 * 60_000));
			lastTs = item.ts;
		}
		return out;
	};
}
