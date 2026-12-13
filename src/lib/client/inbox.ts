import type { RoomSummary } from '#lib/protocol.ts';

export function unreadState(r: RoomSummary): 'mention' | 'unread' | undefined {
	if (r.membership === 'invited') return 'mention';
	if (r.notificationMode === 'mute') return;
	const { mentions, marked, notifications, messages } = r.unread;
	if (mentions || (r.isDm && notifications)) return 'mention';
	if (marked || notifications || (messages && r.notificationMode !== 'mentions')) return 'unread';
	return undefined;
}

type Group = { id: string; name: string; rooms: RoomSummary[] };
export const pitch = 62;

export function inboxGroups(
	joined: RoomSummary[],
	invites: RoomSummary[],
	query: string,
	space?: Group[]
): Group[] {
	const term = query.trim().toLowerCase();
	const match = (r: RoomSummary) => !term || r.name.toLowerCase().includes(term);
	if (space) return space.map((g) => ({ ...g, rooms: g.rooms.filter(match) })).filter((g) => g.rooms.length);
	const pending = invites.filter(match);
	const pinned: RoomSummary[] = [],
		recent: RoomSummary[] = [],
		low: RoomSummary[] = [];
	for (const r of joined) {
		if (match(r)) (r.isFavourite ? pinned : r.isLowPriority ? low : recent).push(r);
	}
	return [
		{ id: 'invites', name: 'Invites', rooms: pending },
		{ id: 'pinned', name: 'Pinned', rooms: pinned },
		{ id: 'recent', name: pinned.length ? 'Recent' : pending.length ? 'Chats' : '', rooms: recent },
		{ id: 'low', name: 'Low priority', rooms: low }
	].filter((g) => g.rooms.length);
}

// One coordinate system for rendering, prefetch, keyboard navigation and focus.
// A category can include the same chat as another category.
export function arrange(groups: Group[], hidden: Record<string, boolean>) {
	let y = 0;
	const order: { room: RoomSummary; top: number }[] = [];
	const sections = groups.map((group) => {
		const collapsed = !!group.name && !!hidden[group.id];
		const header = group.name ? 44 : 6;
		const top = y + header;
		const first = order.length;
		const count = collapsed ? 0 : group.rooms.length;
		for (let i = 0; i < count; ++i) order.push({ room: group.rooms[i], top: top + pitch * i });
		const height = Math.max(0, count * pitch - 2);
		y = top + height;
		return { group, collapsed, header, top, first, count, height };
	});
	return { sections, order };
}

export function visibleRows(
	section: ReturnType<typeof arrange>['sections'][number],
	scroll: number,
	height: number,
	focus?: string
) {
	const { group, count, top } = section;
	const margin = 16;
	const start = Math.max(0, Math.floor((scroll - top) / pitch) - margin);
	const end = Math.min(count, Math.ceil((scroll + height - top) / pitch) + margin);
	const rows: number[] = [];
	for (let i = start; i < end; ++i) rows.push(i);
	// Keep tab traversal working even after the user scrolls away from a focused row.
	if (focus && count) {
		const at = group.rooms.findIndex((r) => r.id === focus);
		if (at >= 0) {
			for (let i = Math.max(0, at - 1); i <= Math.min(count - 1, at + 1); i++)
				if (i < start || i >= end) rows.push(i);
			rows.sort((a, b) => a - b);
		}
	}
	return rows;
}

export function adjacent(
	order: ReturnType<typeof arrange>['order'],
	current: string | undefined,
	down: boolean,
	unread: boolean
) {
	const step = down ? 1 : -1;
	let i = order.findIndex((x) => x.room.id === current);
	if (i === -1 && !down) i = order.length;
	for (i += step; i >= 0 && i < order.length; i += step) {
		const entry = order[i];
		if (entry.room.id !== current && (!unread || unreadState(entry.room))) return entry;
	}
	return undefined;
}
