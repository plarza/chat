// People: room members, extended profiles (banner and name colour), presence, and who you ignore.
// Everything loads on first use and is shared by every view that shows a person.

import type { Member } from '#lib/protocol.ts';
import { SvelteMap } from 'svelte/reactivity';
import { sdk } from './bridge.ts';
import { api } from './api.ts';

const enc = encodeURIComponent;

/** Profile fields beyond name and avatar (custom profile fields, in the spec since v1.16). */
export interface Extended {
	banner?: string;
	color?: { onDark: string; onLight: string };
}

export type Presence = 'online' | 'unavailable' | 'offline';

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
	private membersAt = new Map<string, number>();
	private profiles = new SvelteMap<string, Extended>();
	private profilesAt = new Map<string, number>();
	private presences = new SvelteMap<string, Presence>();
	private watched = new Map<string, number>();
	ignored = $state<string[]>([]);

	/** A room's member, loading the room's members on first ask. */
	member(roomId: string | undefined, userId: string): Member | undefined {
		if (!roomId) return undefined;
		this.loadMembers(roomId);
		return this.members.get(roomId)?.get(userId);
	}

	loadMembers(roomId: string, force = false) {
		const at = this.membersAt.get(roomId);
		if (!force && at && Date.now() - at < 5 * 60_000) return;
		this.membersAt.set(roomId, Date.now());
		sdk.members(roomId).then(
			(list) => this.members.set(roomId, new Map(list.map((m) => [m.userId, m]))),
			() => this.membersAt.delete(roomId)
		);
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

	/** Whether someone is online. Asking keeps them watched, refreshed every minute. */
	presence(userId: string): Presence | undefined {
		if (!this.watched.has(userId)) {
			this.watched.set(userId, 0);
			void this.refreshPresence(userId);
		}
		return this.presences.get(userId);
	}

	private async refreshPresence(userId: string) {
		try {
			const p = await api.get<{ presence: Presence; currently_active?: boolean; last_active_ago?: number }>(`/_matrix/client/v3/presence/${enc(userId)}/status`);
			// "online" that hasn't been active for a while reads as away.
			const stale = p.presence === 'online' && !p.currently_active && (p.last_active_ago ?? 0) > 10 * 60_000;
			this.presences.set(userId, stale ? 'unavailable' : p.presence);
		} catch {
			this.presences.set(userId, 'offline');
		}
		this.watched.set(userId, Date.now());
	}

	constructor() {
		setInterval(() => {
			if (document.visibilityState !== 'visible') return;
			for (const [userId, at] of this.watched) if (Date.now() - at > 60_000) void this.refreshPresence(userId);
		}, 15_000);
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

/** A name colour readable on the current theme: the person's own, or one from their ID. */
export function nameColor(userId: string, ext: Extended | undefined): string {
	if (ext?.color) return `light-dark(${ext.color.onLight}, ${ext.color.onDark})`;
	const hue = [...userId].reduce((h, ch) => (h * 31 + ch.charCodeAt(0)) >>> 0, 0) % 360;
	return `light-dark(oklch(0.5 0.12 ${hue}), oklch(0.8 0.09 ${hue}))`;
}
