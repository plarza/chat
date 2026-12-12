// Custom emoji and stickers: image packs (MSC2545, the format other Matrix clients share).
//
// - Your own pack: account data `im.ponies.user_emotes`.
// - Room packs: state events `im.ponies.room_emotes`, one per state key.
// - Room packs you use everywhere: account data `im.ponies.emote_rooms`.

import { sdk } from './bridge.ts';
import { onForget } from './cache.ts';
import { api, roomState } from './api.ts';

export type Usage = 'emoticon' | 'sticker';

export interface PackImage {
	url: string;
	body?: string;
	info?: Record<string, unknown>;
	usage?: Usage[];
}

export interface PackContent {
	images?: Record<string, PackImage>;
	pack?: { display_name?: string; avatar_url?: string; usage?: Usage[]; attribution?: string };
}

export interface Emote {
	shortcode: string;
	url: string;
	body?: string;
	info?: Record<string, unknown>;
	pack: string;
}

interface Pack {
	/** `user`, or `<roomId>|<stateKey>`. */
	id: string;
	name: string;
	avatar?: string;
	roomId?: string;
	stateKey?: string;
	content: PackContent;
}

const USER_PACK = 'im.ponies.user_emotes';
export const ROOM_PACK = 'im.ponies.room_emotes';
const EMOTE_ROOMS = 'im.ponies.emote_rooms';

const enc = encodeURIComponent;

function images(pack: Pack, usage: Usage): Emote[] {
	const packUsage = pack.content.pack?.usage;
	return Object.entries(pack.content.images ?? {})
		.filter(([, img]) => {
			const u = img.usage ?? packUsage;
			return !u?.length || u.includes(usage);
		})
		.map(([shortcode, img]) => ({ shortcode, url: img.url, body: img.body, info: img.info, pack: pack.id }));
}

class Emotes {
	user = $state.raw<Pack>();
	/** Room packs used in every room. */
	global = $state.raw<Pack[]>([]);
	/** Packs defined in each room, by room id. */
	rooms = $state.raw<Record<string, Pack[]>>({});
	/** `roomId -> stateKeys` from `im.ponies.emote_rooms`. */
	enabled = $state.raw<Record<string, Record<string, unknown>>>({});

	private generation = 0;
	private requests = new Map<string, symbol>();
	clear() {
		this.generation++;
		this.requests.clear();
		this.user = undefined;
		this.rooms = {};
		this.global = [];
		this.enabled = {};
	}

	async load() {
		const token = ++this.generation;
		// A read that fails leaves what's here alone: taken for empty, the next save would replace
		// every emoji with just the change.
		const [user, rooms] = await Promise.all([
			sdk.getAccountData(USER_PACK) as Promise<PackContent | undefined>,
			sdk.getAccountData(EMOTE_ROOMS) as Promise<{ rooms?: Record<string, Record<string, unknown>> } | undefined>
		]);
		if (token !== this.generation) return;
		this.user = { id: 'user', name: user?.pack?.display_name ?? 'Your emoji', avatar: user?.pack?.avatar_url, content: user ?? {} };
		this.enabled = rooms?.rooms ?? {};
		const global: Pack[] = [];
		await Promise.all(
			Object.entries(this.enabled).flatMap(([roomId, keys]) =>
				Object.keys(keys).map(async (stateKey) => {
					const content = await api.get<PackContent>(`/_matrix/client/v3/rooms/${enc(roomId)}/state/${ROOM_PACK}/${enc(stateKey)}`).catch(() => undefined);
					if (content?.images) global.push(this.roomPack(roomId, stateKey, content));
				})
			)
		);
		if (token === this.generation) this.global = global;
	}

	roomPack(roomId: string, stateKey: string, content: PackContent): Pack {
		return { id: `${roomId}|${stateKey}`, name: content.pack?.display_name ?? 'Room emoji', avatar: content.pack?.avatar_url, roomId, stateKey, content };
	}

	async loadRoom(roomId: string, refresh = false) {
		const ticket = Symbol();
		this.requests.set(roomId, ticket);
		const state = await (refresh ? roomState(roomId) : sdk.roomPacks(roomId)).catch(() => undefined);
		if (this.requests.get(roomId) !== ticket) return;
		this.requests.delete(roomId);
		if (!state) return;
		const packs = state.filter((e) => e.type === ROOM_PACK && e.content.images).map((e) => this.roomPack(roomId, e.state_key, e.content as PackContent));
		if (!packs.length && !this.rooms[roomId]) return;
		const next = { ...this.rooms };
		delete next[roomId];
		if (packs.length) next[roomId] = packs;
		if (Object.keys(next).length > 24) delete next[Object.keys(next)[0]];
		this.rooms = next;
	}

	/** Every pack usable in a room: yours, the room's own, then the ones used everywhere. */
	packs(roomId?: string): Pack[] {
		const seen = new Set<string>();
		return [this.user, ...(roomId ? (this.rooms[roomId] ?? []) : []), ...this.global].filter((p): p is Pack => {
			if (!p || seen.has(p.id) || !Object.keys(p.content.images ?? {}).length) return false;
			seen.add(p.id);
			return true;
		});
	}

	emoticons(roomId?: string): Emote[] {
		return this.packs(roomId).flatMap((p) => images(p, 'emoticon'));
	}
	stickers(roomId?: string): Emote[] {
		return this.packs(roomId).flatMap((p) => images(p, 'sticker'));
	}
	byPack(roomId: string | undefined, usage: Usage) {
		return this.packs(roomId).map((p) => ({ pack: p, images: images(p, usage) })).filter((g) => g.images.length);
	}

	async saveUser(content: PackContent) {
		await sdk.setAccountData({ type: USER_PACK, content });
		this.user = { id: 'user', name: content.pack?.display_name ?? 'Your emoji', avatar: content.pack?.avatar_url, content };
	}

	async setEverywhere(roomId: string, stateKey: string, on: boolean) {
		// Never from a list that didn't load: saving it would drop every other room's.
		if (!this.user) await this.load();
		const next = structuredClone($state.snapshot(this.enabled)) as Record<string, Record<string, unknown>>;
		if (on) (next[roomId] ??= {})[stateKey] = {};
		else {
			delete next[roomId]?.[stateKey];
			if (next[roomId] && !Object.keys(next[roomId]).length) delete next[roomId];
		}
		await sdk.setAccountData({ type: EMOTE_ROOMS, content: { rooms: next } });
		await this.load();
	}
}

export const emotes = new Emotes();
onForget.add(() => emotes.clear());

/** A shortcode from a file name: lowercase letters, digits, dashes and underscores. */
export function shortcodeFrom(name: string) {
	return (
		name
			.replace(/\.[^.]+$/, '')
			.toLowerCase()
			.replace(/[^a-z0-9_-]+/g, '_')
			.replace(/^_+|_+$/g, '') || 'emoji'
	);
}
