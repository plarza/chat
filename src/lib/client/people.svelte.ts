// People: room members, extended profiles (banner and name colour), presence, and who you ignore.
// Everything loads on first use and is shared by every view that shows a person.

import type { Member } from '#lib/protocol.ts';
import { SvelteMap } from 'svelte/reactivity';
import { sdk } from './bridge.ts';
import { api } from './api.ts';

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
	private members = new SvelteMap<string, Map<string, Member>>();
	private lists = new Map<string, { at: number; list: Member[] }>();
	private loading = new Map<string, Promise<Member[]>>();
	private profiles = new SvelteMap<string, Extended>();
	private profilesAt = new Map<string, number>();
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
		const request = sdk.members(roomId).then((list) => {
			this.lists.set(roomId, { at: Date.now(), list });
			this.members.set(roomId, new Map(list.map((m) => [m.userId, m])));
			return list;
		}).finally(() => this.loading.delete(roomId));
		this.loading.set(roomId, request);
		return request;
	}

	/** Banner and colour, fetched once every ten minutes at most. */
	extended(userId: string): Extended | undefined {
		const at = this.profilesAt.get(userId);
		if (!at || Date.now() - at > 10 * 60_000) {
			this.profilesAt.set(userId, Date.now());
			api.get<Record<string, unknown>>(`/_matrix/client/v3/profile/${enc(userId)}`).then(
				(p) => this.profiles.set(userId, extendedFrom(p)),
				() => {}
			);
		}
		return this.profiles.get(userId);
	}

	async setExtended(userId: string, key: string, value: unknown) {
		if (value === undefined) await api.del(`/_matrix/client/v3/profile/${enc(userId)}/${enc(key)}`);
		else await api.put(`/_matrix/client/v3/profile/${enc(userId)}/${enc(key)}`, { [key]: value });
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
		const n = this.watchers.get(userId) ?? 0;
		this.watchers.set(userId, n + 1);
		if (n === 0 && Date.now() - (this.fetchedAt.get(userId) ?? 0) > 60_000) void this.refreshPresence(userId);
		return () => {
			const left = (this.watchers.get(userId) ?? 1) - 1;
			if (left > 0) this.watchers.set(userId, left);
			else this.watchers.delete(userId);
		};
	}

	/** Your own presence just changed (you came back): show it now, not in a minute. */
	refreshOwn(userId: string | undefined) {
		if (userId && this.watchers.has(userId)) setTimeout(() => void this.refreshPresence(userId), 1500);
	}

	private watchers = new Map<string, number>();
	private fetchedAt = new Map<string, number>();
	private inflight = new Set<string>();

	private async refreshPresence(userId: string) {
		if (this.inflight.has(userId)) return;
		this.inflight.add(userId);
		this.fetchedAt.set(userId, Date.now());
		try {
			const p = await api.get<{ presence: Presence; currently_active?: boolean; last_active_ago?: number }>(`/_matrix/client/v3/presence/${enc(userId)}/status`);
			// "online" that hasn't been active for a while reads as away.
			const stale = p.presence === 'online' && !p.currently_active && (p.last_active_ago ?? 0) > 10 * 60_000;
			this.presences.set(userId, stale ? 'unavailable' : p.presence);
		} catch {
			// No presence for them (a server that doesn't share it): no dot, rather than a wrong one.
			this.presences.delete(userId);
		} finally {
			this.inflight.delete(userId);
		}
	}

	private refreshWatched(olderThan: number) {
		if (document.visibilityState !== 'visible') return;
		for (const userId of this.watchers.keys()) if (Date.now() - (this.fetchedAt.get(userId) ?? 0) > olderThan) void this.refreshPresence(userId);
	}

	constructor() {
		if (typeof document === 'undefined') return;
		setInterval(() => this.refreshWatched(60_000), 15_000);
		document.addEventListener('visibilitychange', () => this.refreshWatched(15_000));
	}

	async loadIgnored() {
		this.ignored = await sdk.ignoredUsers().catch(() => []);
	}
	async setIgnored(userId: string, on: boolean) {
		await (on ? sdk.ignoreUser(userId) : sdk.unignoreUser(userId));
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
