import type { MessageHit, RoomSummary } from '#lib/protocol.ts';

export function unreadState(r: RoomSummary): 'mention' | 'unread' | undefined {
	if (r.membership === 'invited') return 'mention';
	if (r.notificationMode === 'mute') return;
	const { mentions, marked, notifications, messages } = r.unread;
	if (mentions || (r.isDm && notifications)) return 'mention';
	if (marked || notifications || (messages && r.notificationMode !== 'mentions')) return 'unread';
	return undefined;
}

type Group = { id: string; name: string; rooms: RoomSummary[] };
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

/** The list as it's drawn: headings, chats, and the messages a search found. A category can hold the same chat as another. */
export type Line =
	| { key: string; head: { id: string; name: string }; collapsed: boolean }
	| { key: string; room: RoomSummary }
	| { key: string; hit: MessageHit };

export function lines(groups: Group[], hidden: Record<string, boolean>, hits: MessageHit[] = []): Line[] {
	const out: Line[] = [];
	for (const g of groups) {
		const collapsed = !!g.name && !!hidden[g.id];
		if (g.name) out.push({ key: `#${g.id}`, head: g, collapsed });
		if (!collapsed) for (const room of g.rooms) out.push({ key: `${g.id}/${room.id}`, room });
	}
	if (hits.length) out.push({ key: '#messages', head: { id: 'messages', name: 'Messages' }, collapsed: false });
	for (const hit of hits) out.push({ key: hit.eventId, hit });
	return out;
}

/** The chat before or after the open one, or the next with something unread. */
export function adjacent(list: Line[], current: string | undefined, down: boolean, unread: boolean) {
	const chats = list.filter((l) => 'room' in l);
	const step = down ? 1 : -1;
	let i = chats.findIndex((x) => x.room.id === current);
	if (i === -1 && !down) i = chats.length;
	for (i += step; i >= 0 && i < chats.length; i += step) {
		const entry = chats[i];
		if (entry.room.id !== current && (!unread || unreadState(entry.room))) return entry;
	}
	return undefined;
}
