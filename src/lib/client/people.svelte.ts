// People: room members, extended profiles (banner and name colour), presence, and who you ignore.
// Everything loads on first use and is shared by every view that shows a person.

import type { Member } from '#lib/protocol.ts';
import { SvelteMap } from 'svelte/reactivity';
import { sdk } from './bridge.ts';
import { api } from './api.ts';
import { onForget } from './cache.ts';

const enc = encodeURIComponent;

/** Profile fields beyond name and avatar (custom profile fields, in the spec since v1.16). */
interface Extended {
	banner?: string;
	color?: { onDark: string; onLight: string };
}

type Presence = 'online' | 'unavailable' | 'offline';

// Banner: MSC4427 (`m.banner_url`, unstable `chat.commet.profile_banner`).
// Colour: MSC4522 (`m.color_preference`, unstable `eu.she-a.color`), `{ on_dark, on_light }`.
// Read the stable names first, write the unstable ones until the proposals land.
export const BANNER_KEY = 'chat.commet.profile_banner';
export const COLOR_KEY = 'eu.she-a.color';
const hex = (v: unknown) => (typeof v === 'string' && /^#([0-9a-f]{3}|[0-9a-f]{6})$/i.test(v) ? v : undefined);

function extendedFrom(p: Record<string, unknown>): Extended {
	const banner = [p['m.banner_url'], p[BANNER_KEY]].find((v): v is string => typeof v === 'string' && v.startsWith('mxc://'));
	let color: Extended['color'];
	for (const key of ['m.color_preference', COLOR_KEY]) {
		const v = p[key] as { on_dark?: unknown; on_light?: unknown } | undefined;
		const dark = hex(v?.on_dark) ?? hex(v?.on_light);
		const light = hex(v?.on_light) ?? hex(v?.on_dark);
		if (dark && light) {
			color = { onDark: dark, onLight: light };
			break;
		}
	}
	return { banner, color };
}

class People {
	private generation = 0;
	private timer?: ReturnType<typeof setTimeout>;
	private nextRefresh = Infinity;
	private members = new SvelteMap<string, Map<string, Member>>();
	private lists = new Map<string, { at: number; list: Member[] }>();
	private loading = new Map<string, Promise<Member[]>>();
	private profiles = new SvelteMap<string, Extended>();
	private profilesAt = new Map<string, { at: number }>();
	private presences = new SvelteMap<string, Presence>();
	ignored = $state<string[]>([]);

	/** A room's member, loading the room's members on first ask. */
	member(roomId: string | undefined, userId: string): Member | undefined {
		if (!roomId) return undefined;
		if (!this.cachedMembers(roomId) && !this.loading.has(roomId)) void this.membersOf(roomId).catch(() => {});
		return this.members.get(roomId)?.get(userId);
	}

	cachedMembers(roomId: string) {
		const entry = this.lists.get(roomId);
		return entry && Date.now() - entry.at < 5 * 60_000 ? entry.list : undefined;
	}

	// Mentions, profiles, receipts and the member pane share a single request.
	// A refresh also replaces the list used by the next mention lookup.
	membersOf(roomId: string, refresh = false): Promise<Member[]> {
		const cached = !refresh && this.cachedMembers(roomId);
		if (cached) return Promise.resolve(cached);
		const pending = this.loading.get(roomId);
		if (pending) return pending;
		const token = this.generation;
		const request = sdk.members(roomId).then((list) => {
			if (token !== this.generation) return [];
			this.lists.delete(roomId);
			if (this.lists.size >= 24) {
				const stale = this.lists.keys().next().value!;
				this.lists.delete(stale);
				this.members.delete(stale);
			}
			this.lists.set(roomId, { at: Date.now(), list });
			this.members.set(roomId, new Map(list.map((m) => [m.userId, m])));
			return list;
		}).finally(() => { if (token === this.generation) this.loading.delete(roomId); });
		this.loading.set(roomId, request);
		return request;
	}

	/** Banner and colour, fetched once every ten minutes at most. */
	extended(userId: string): Extended | undefined {
		const prior = this.profilesAt.get(userId);
		if (!prior || Date.now() - prior.at > 10 * 60_000) {
			// Object identity distinguishes two reads started in the same
			// millisecond, and clearing the map retires the old account.
			const request = { at: Date.now() };
			this.profilesAt.set(userId, request);
			api.get<Record<string, unknown>>(`/_matrix/client/v3/profile/${enc(userId)}`).then(
				(p) => { if (this.profilesAt.get(userId) === request) this.profiles.set(userId, extendedFrom(p)); },
				() => {}
			);
		}
		return this.profiles.get(userId);
	}

	async setExtended(userId: string, key: string, value: unknown) {
		const token = this.generation;
		if (value === undefined) await api.del(`/_matrix/client/v3/profile/${enc(userId)}/${enc(key)}`);
		else await api.put(`/_matrix/client/v3/profile/${enc(userId)}/${enc(key)}`, { [key]: value });
		if (token !== this.generation) return;
		this.profilesAt.delete(userId);
		this.extended(userId);
	}

	// Presence comes by asking: simplified sliding sync doesn't carry it. Avatars that show it
	// watch the person while they're on screen; the watched are asked again every minute while
	// this tab is in front, and as soon as it comes back.

	/** Whether someone is online, away or offline, as last heard; watch them to keep it fresh. */
	presence(userId: string): Presence | undefined {
		return this.presences.get(userId);
	}

	/** Keep someone's presence fresh while it's shown. Returns the unwatch. */
	watchPresence(userId: string): () => void {
		const row = this.watchers.get(userId) ?? {
			count: 0,
			// Give a fast scroll a chance to take the avatar back off screen.
			due: Math.max(Date.now() + 64, (this.fetchedAt.get(userId) ?? 0) + 60_000)
		};
		if (++row.count === 1) {
			this.watchers.set(userId, row);
			this.schedule(row.due);
		}
		let watching = true;
		return () => {
			if (!watching || this.watchers.get(userId) !== row) return;
			watching = false;
			if (--row.count === 0) this.watchers.delete(userId);
			if (!this.watchers.size) this.cancel();
		};
	}

	refreshOwn(userId: string | undefined) {
		const row = userId ? this.watchers.get(userId) : undefined;
		if (!row) return;
		row.due = Math.min(row.due, Date.now() + 1500);
		this.schedule(row.due);
	}

	private watchers = new Map<string, { count: number; due: number }>();
	private fetchedAt = new Map<string, number>();
	private inflight = new Set<string>();
	private static readonly concurrent = 4;

	private async refreshPresence(userId: string) {
		if (this.inflight.has(userId)) return;
		const token = this.generation;
		this.inflight.add(userId);
		try {
			const p = await api.get<{ presence: Presence; currently_active?: boolean; last_active_ago?: number }>(`/_matrix/client/v3/presence/${enc(userId)}/status`);
			if (token !== this.generation) return;
			const stale = p.presence === 'online' && !p.currently_active && (p.last_active_ago ?? 0) > 10 * 60_000;
			this.presences.set(userId, stale ? 'unavailable' : p.presence);
		} catch {
			if (token === this.generation) this.presences.delete(userId);
		} finally {
			if (token === this.generation) {
				this.inflight.delete(userId);
				const now = Date.now();
				this.fetchedAt.delete(userId);
				this.fetchedAt.set(userId, now);
				const row = this.watchers.get(userId);
				if (row) row.due = Math.min(row.due, now + 60_000);
				// Scrolling through a large directory shouldn't retain every
				// status for the lifetime of the tab.
				for (const id of this.fetchedAt.keys()) {
					if (this.fetchedAt.size <= 256) break;
					if (this.watchers.has(id)) continue;
					this.fetchedAt.delete(id);
					this.presences.delete(id);
				}
				this.refresh();
			}
		}
	}

	private cancel() {
		clearTimeout(this.timer);
		this.timer = undefined;
		this.nextRefresh = Infinity;
	}

	private schedule(when: number) {
		if (when >= this.nextRefresh || document.hidden || this.inflight.size >= People.concurrent) return;
		clearTimeout(this.timer);
		this.nextRefresh = when;
		this.timer = setTimeout(() => {
			this.nextRefresh = Infinity;
			this.timer = undefined;
			this.refresh();
		}, Math.max(0, when - Date.now()));
	}

	private refresh() {
		if (document.hidden) return;
		const now = Date.now();
		let next = Infinity;
		for (const [id, row] of this.watchers) {
			if (this.inflight.size >= People.concurrent) return;
			if (this.inflight.has(id)) continue;
			if (row.due > now) next = Math.min(next, row.due);
			else {
				row.due = Infinity;
				void this.refreshPresence(id);
			}
		}
		this.schedule(next);
	}

	constructor() {
		if (typeof document === 'undefined') return;
		document.addEventListener('visibilitychange', () => {
			this.cancel();
			if (document.hidden) return;
			const now = Date.now();
			for (const row of this.watchers.values()) if (row.due <= now + 45_000) row.due = now;
			this.refresh();
		});
		onForget.add(() => {
			this.generation++;
			this.cancel();
			this.members.clear();
			this.lists.clear();
			this.loading.clear();
			this.profiles.clear();
			this.profilesAt.clear();
			this.presences.clear();
			this.watchers.clear();
			this.inflight.clear();
			this.fetchedAt.clear();
			this.ignored = [];
		});
	}

	async setIgnored(userId: string, on: boolean) {
		const token = this.generation;
		await (on ? sdk.ignoreUser(userId) : sdk.unignoreUser(userId));
		if (token !== this.generation) return;
		this.ignored = on ? [...new Set([...this.ignored, userId])] : this.ignored.filter((u) => u !== userId);
	}
}

export const people = new People();

/** The fill behind someone's initial when they have no picture: their name colour, or their own hue. */
export function avatarTint(userId: string, ext: Extended | undefined): string {
	if (ext?.color) return ext.color.onLight;
	// Hues that hold up as a big fill: no olives or mustards.
	const HUES = [255, 280, 305, 335, 15, 40, 165, 195, 225];
	const hash = [...userId].reduce((h, ch) => (h * 31 + ch.charCodeAt(0)) >>> 0, 0);
	return `oklch(0.6 0.16 ${HUES[hash % HUES.length]})`;
}

/** The colour someone chose for their name, readable in light and dark; none if they didn't choose one. */
export function nameColor(ext: Extended | undefined): string | undefined {
	return ext?.color && `light-dark(${ext.color.onLight}, ${ext.color.onDark})`;
}
