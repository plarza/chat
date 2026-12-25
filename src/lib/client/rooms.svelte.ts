import { SvelteMap } from 'svelte/reactivity';
import type { RoomSummary, RoomsEvent, Space } from '#lib/protocol.ts';
import { discardPreview, type Remembered } from './cache.ts';
import { sdk } from './bridge.ts';

export const SPACE_ORDER = 'network.aza.chat.space_order';

// Keep the engine's authoritative order distinct from a partial startup list.
// A change to another room should not invalidate the open conversation.
class Directory {
	private readonly rows = new SvelteMap<string, RoomSummary>();
	readonly live = new SvelteMap<string, RoomSummary>();
	private sequence: string[] = [];
	private fallback?: string[];
	order = $state.raw<string[]>([]);
	loaded = $state(false);
	spaces = $state.raw<Space[]>([]);
	spaceOrder = $state.raw<string[]>([]);
	private graph = $derived(new Map(this.spaces.map((space) => [space.id, space])));

	reset() {
		this.sequence = [];
		this.fallback = undefined;
		this.rows.clear();
		this.live.clear();
		this.order = [];
		this.loaded = false;
		this.spaces = [];
		this.spaceOrder = [];
	}

	restore(data: Remembered) {
		this.fallback = data.order;
		this.order = data.order;
		for (const row of data.rooms) this.rows.set(row.id, row);
		this.spaceOrder = data.spaceOrder;
		this.spaces = data.spaces;
	}

	apply(update: RoomsEvent) {
		const before = this.sequence;
		if (update.first) {
			if (!update.loaded && this.order.length) this.fallback ??= this.order;
			this.live.clear();
		}
		if (update.first || before.length !== update.rooms.length || update.rooms.some((r, i) => r.id !== before[i])) this.sequence = update.rooms.map((r) => r.id);
		for (const row of update.changed) {
			discardPreview(row.id);
			this.live.set(row.id, row);
			this.rows.set(row.id, row);
		}
		if (before !== this.sequence || (update.loaded && this.fallback)) {
			const keep = new Set(this.sequence);
			for (const id of before) if (!keep.has(id)) { this.live.delete(id); discardPreview(id); }
			if (!update.loaded && this.fallback) {
				this.order = [...this.sequence, ...this.fallback.filter((id) => !keep.has(id))];
			} else {
				for (const id of this.order) if (!keep.has(id)) this.rows.delete(id);
				this.order = this.sequence;
				this.fallback = undefined;
			}
		}
		this.loaded = update.loaded;
	}

	get(id?: string) { return id ? this.rows.get(id) : undefined; }
	space(id: string) { return this.graph.get(id); }
	private ordered = $derived(this.order.map((id) => this.rows.get(id)).filter((r): r is RoomSummary => !!r));
	all = $derived(this.ordered.filter((r) => !r.isSpace));
	joined = $derived(this.all.filter((r) => r.membership !== 'invited'));
	invites = $derived(this.ordered.filter((r) => r.membership === 'invited'));
	inSpaces = $derived(new Set(this.spaces.flatMap((s) => s.descendants)));
	topSpaces = $derived.by(() => {
		const rank = new Map(this.spaceOrder.map((id, i) => [id, i]));
		return this.spaces.filter((s) => !s.level).sort((a, b) => (rank.get(a.id) ?? Infinity) - (rank.get(b.id) ?? Infinity));
	});

	setSpaces(list: Space[]) {
		const edges = new Map(list.map((s) => [s.id, s.descendants]));
		this.spaces = list.map((s) => {
			const seen = new Set([s.id]);
			const stack = s.descendants.slice().reverse();
			while (stack.length) {
				const id = stack.pop()!;
				if (seen.has(id)) continue;
				seen.add(id);
				const children = edges.get(id);
				if (children) for (let i = children.length - 1; i >= 0; i--) stack.push(children[i]);
			}
			seen.delete(s.id);
			return { ...s, descendants: [...seen] };
		});
	}

	moveSpace(id: string, before?: string) {
		if (id === before) return;
		const prior = this.spaceOrder;
		const next = this.topSpaces.map((s) => s.id).filter((x) => x !== id);
		const index = before ? next.indexOf(before) : -1;
		next.splice(index < 0 ? next.length : index, 0, id);
		this.spaceOrder = next;
		void sdk.setAccountData({ type: SPACE_ORDER, content: { order: next } }).catch(() => {
			if (this.spaceOrder === next) this.spaceOrder = prior;
		});
	}

	categories(id: string) {
		const parent = this.graph.get(id);
		if (!parent) return [];
		const wanted = new Set(parent.descendants);
		const children = this.spaces.filter((s) => wanted.has(s.id));
		const owner = new Map<string, string>();
		for (const sub of children.slice().sort((a, b) => a.level - b.level)) {
			for (const child of sub.descendants) owner.set(child, sub.id);
		}
		const groups = new Map<string, RoomSummary[]>();
		for (const r of this.joined) {
			if (!wanted.has(r.id)) continue;
			const dest = owner.get(r.id) ?? id;
			const entries = groups.get(dest);
			if (entries) entries.push(r);
			else groups.set(dest, [r]);
		}
		return [{ id, name: '', rooms: groups.get(id) ?? [] }, ...children.filter((s) => groups.has(s.id))
			.map((s) => ({ id: s.id, name: s.name, rooms: groups.get(s.id)! }))];
	}

	badge(rows: RoomSummary[]) {
		let mentions = 0;
		/** How many chats have something new. */
		let unread = 0;
		for (const r of rows) {
			if (r.notificationMode === 'mute') continue;
			mentions += r.isDm ? r.unread.notifications : r.unread.mentions;
			if (r.unread.marked || r.unread.notifications > 0 || (r.notificationMode !== 'mentions' && r.unread.messages > 0)) unread++;
		}
		return { mentions, unread };
	}
	spaceBadge(id: string) {
		const members = this.graph.get(id)?.descendants ?? [];
		return this.badge(members.map((key) => this.rows.get(key)).filter((r): r is RoomSummary => !!r && !r.isSpace && r.membership !== 'invited'));
	}
}

export const rooms = new Directory();
