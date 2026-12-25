// A chat from its first message to its last, as the list shows it: the engine's pages of it
// (sdk/src/store/pages.rs), then its live end as a page of its own. Which pages there are is read
// once, whatever the chat's length; what's in them comes ahead of the scroll.

import { untrack } from 'svelte';
import { IndexRows, type LoadedPage, type PageEntry } from '#ui';
import type { PageContent, PageInfo, TEvent, TItem } from '#lib/protocol.ts';
import { sdk, subscribe } from './bridge.ts';
import { keyOf, timelineRows, type Row, type RowOptions } from './timeline-rows.ts';

/** The live end: after every other page. */
export const LIVE = Number.MAX_SAFE_INTEGER;
/** Pages kept once read, for going back to them. */
const KEPT = 64;

/** What a page's height hangs on: how wide the messages are, how large their text is, and how they're laid out. */
export interface Look {
	width: number;
	text: number;
	bubbles: boolean;
}
const nameOf = (l: Look) => `${Math.round(l.width)} ${l.text} ${l.bubbles ? 'bubbles' : 'rows'}`;

/** Lines as `Shape` counts them: where one holds so many ems. */
const EMS = [8, 12, 16, 24, 32, 48, 64, 96];
/** Between two widths that are known, by how much wider they are. */
function linesAt(lines: ArrayLike<number>, ems: number) {
	if (ems <= EMS[0]) return (lines[0] * EMS[0]) / Math.max(ems, 1);
	const k = EMS.findIndex((e) => e >= ems);
	if (k < 0) return lines[7];
	const t = (1 / ems - 1 / EMS[k]) / (1 / EMS[k - 1] - 1 / EMS[k]);
	return lines[k] + (lines[k - 1] - lines[k]) * t;
}

/** Where text goes in a message, and what it takes around it, in pixels. */
function measures(l: Look) {
	const line = l.text * 1.5;
	return l.bubbles
		? { line, room: Math.max(160, Math.min(l.width * 0.7, 560) - 26), message: 2, text: 16, group: 34, day: 42, notice: 28, quote: 44, reactions: 30, card: 60, picture: 320 }
		: { line, room: Math.max(160, l.width - 128), message: 4, text: 0, group: 36, day: 54, notice: 26, quote: 24, reactions: 32, card: 64, picture: 360 };
}

/** About how tall a page is, from what's known without reading it. */
function guess(p: PageInfo, l: Look) {
	const s = p.shape;
	if (!s) return (p.rows ?? 160) * 48;
	const m = measures(l), [messages, groups, notices, days, texts, quotes, reactions, , tall, cards] = s;
	return days * m.day + notices * m.notice * 0.6 + groups * m.group + messages * m.message + texts * m.text + quotes * m.quote + reactions * m.reactions + (tall / 64) * m.picture + cards * m.card + linesAt(s.subarray(10), m.room / l.text) * m.line;
}

function guessRow(row: Row, l: Look) {
	const m = measures(l);
	if ('run' in row) return m.notice;
	if (row.item.kind === 'day') return m.day;
	if (row.item.kind !== 'event') return 24;
	const e = row.item, c = e.content;
	let h = m.message + (row.grouped ? 0 : m.group) + (e.replyTo ? m.quote : 0) + (e.reactions.length ? m.reactions : 0);
	if (c.type === 'text') for (const line of c.body.split('\n')) h += Math.max(1, Math.ceil((line.length * 0.5 * l.text) / m.room)) * m.line;
	else if (c.type === 'media' && (c.kind === 'image' || c.kind === 'video')) h += Math.min(1.5, Math.max(0.25, (c.media.height ?? 3) / (c.media.width ?? 4))) * m.picture;
	else if (c.type === 'notice') return m.notice;
	else h += m.card;
	return h + (c.type === 'text' ? m.text : 0);
}

const midnight = (ts: number) => new Date(ts).setHours(0, 0, 0, 0);

export class ChatHistory {
	readonly rows: IndexRows<Row>;
	private info = new Map<number, PageInfo>();
	private kept = new Map<number, PageContent>();
	private live: readonly Row[] = [];
	private look: Look = { width: 720, text: 16, bubbles: false };
	private opts: RowOptions = { showDeleted: false, showUpdates: false };
	private project = timelineRows();
	private below = 0;
	private stop?: () => void;
	private closed = false;
	/** The last message before the live end: the day and who's speaking go on from it. */
	lead = $state.raw<TItem>();
	/** Which pages there are is known. */
	ready = $state(false);

	constructor(readonly room: string) {
		this.rows = new IndexRows<Row>({
			key: keyOf,
			height: (row) => guessRow(row, this.look),
			load: (ids) => this.load(ids),
			measured: (news) => {
				const pages = news.filter((n) => n.page !== LIVE && n.look === nameOf(this.look));
				for (const n of pages) Object.assign(this.info.get(n.page) ?? {}, { height: n.height, look: n.look });
				if (pages.length) void sdk.measured({ roomId: room, look: nameOf(this.look), pages: pages.map((n) => [n.page, n.height]) }).catch(() => {});
			}
		});
		this.rows.open({ look: nameOf(this.look), pages: [LIVE, 0, 0, Date.now()], loaded: [{ page: LIVE, rows: [] }] });
	}

	/** The live end as it is now. */
	show(live: readonly Row[]) {
		this.live = live;
		this.rows.change({ loaded: [{ page: LIVE, rows: live }] });
	}

	/** Its pages, once it's known where the live end begins. */
	async open(below: number) {
		if (this.closed || (this.ready && this.below === below)) return;
		this.below = below;
		if (!below) {
			this.ready = true;
			return;
		}
		this.stop ??= subscribe(`pages:${this.room}`, (ids) => void this.changed(ids));
		const table = await sdk.pageTable({ roomId: this.room, below });
		if (this.closed || this.below !== below) return;
		const here = table.filter((p) => !p.coming);
		for (const p of here) this.info.set(p.id, p);
		// The nearest pages at once, so the first scroll finds them.
		const near = here.slice(-2).map((p) => p.id), loaded = await this.load(near);
		if (this.closed || this.below !== below) return;
		this.lead = near.map((id) => this.kept.get(id)?.items.at(-1)).filter((i) => i).at(-1);
		this.rows.change({ pages: here.map((p) => this.entry(p)), loaded });
		this.ready = true;
	}

	/** Heights go by these from now on. */
	resize(look: Look) {
		if (nameOf(look) === nameOf(this.look)) return;
		this.look = look;
		this.rows.change({ look: nameOf(look), pages: [...this.info.values()].map((p) => this.entry(p)) });
	}

	/** Rows are made with these from now on. */
	arrange(opts: RowOptions) {
		const was = this.opts;
		if (was.reveal === opts.reveal && was.fullyRead === opts.fullyRead && was.showDeleted === opts.showDeleted && was.showUpdates === opts.showUpdates) return;
		this.opts = opts;
		this.rows.change({ loaded: this.held() });
	}

	private entry(p: PageInfo): PageEntry {
		const known = p.height !== undefined && p.look === nameOf(this.look);
		return [p.id, p.rows ?? 160, known ? p.height! : guess(p, this.look), p.time ?? 0];
	}

	private held(): LoadedPage<Row>[] {
		return [...this.kept.values()].map((c) => ({ page: c.id, rows: this.arranged(c) }));
	}

	/** A page as rows: its messages with the days between them, each standing as its neighbours have it. */
	private arranged(c: PageContent): Row[] {
		const source: TItem[] = [];
		let day = c.before?.kind === 'event' ? midnight(c.before.ts) : undefined;
		if (c.before) source.push(c.before);
		for (const item of c.items) {
			if (item.kind === 'event' && midnight(item.ts) !== day) {
				day = midnight(item.ts);
				source.push({ kind: 'day', id: `day:${item.id}`, ts: day });
			}
			source.push(item);
		}
		if (c.after?.kind === 'event' && midnight(c.after.ts) === day) source.push(c.after);
		const mine = new Set(c.items);
		return this.project(source, this.opts).filter((row) => ('run' in row ? row.run.some((e) => mine.has(e)) : row.item.kind !== 'event' || mine.has(row.item)));
	}

	private async load(ids: number[]): Promise<LoadedPage<Row>[]> {
		const missing = ids.filter((id) => id !== LIVE && !this.kept.has(id));
		if (missing.length) for (const c of await sdk.pages({ roomId: this.room, at: missing })) this.keep(c);
		return ids.map((id) => {
			const c = this.kept.get(id);
			if (c) this.keep(c);
			return { page: id, rows: id === LIVE ? this.live : c ? this.arranged(c) : [] };
		});
	}

	/** Those looked at longest ago go. */
	private keep(c: PageContent) {
		this.kept.delete(c.id);
		this.kept.set(c.id, c);
		for (const id of this.kept.keys()) {
			if (this.kept.size <= KEPT) break;
			this.kept.delete(id);
		}
	}

	/** Pages that aren't what they were; -1: any of them. */
	private async changed(ids: number[]) {
		if (this.closed || !this.ready) return;
		const all = ids.includes(-1), some = ids.filter((id) => id >= 0 && id < this.below);
		const stale = [...this.kept.keys()].filter((id) => all || some.includes(id));
		for (const id of stale) this.kept.delete(id);
		const table = some.length ? await sdk.pageTable({ roomId: this.room, below: this.below, only: some }) : [];
		const loaded = stale.length ? await this.load(stale) : [];
		if (this.closed) return;
		const here = table.filter((p) => !p.coming);
		for (const p of here) this.info.set(p.id, p);
		this.rows.change({ pages: here.map((p) => this.entry(p)), loaded });
	}

	/** Where a message is, wherever in the chat, its page ready to be shown. */
	async find(eventId: string): Promise<{ page: number; key: string } | undefined> {
		const page = await sdk.findPage({ roomId: this.room, eventId });
		if (page === null || page >= this.below) return undefined;
		const [{ rows }] = await this.load([page]);
		const hit = rows.find((row) => 'item' in row && row.item.kind === 'event' && (row.item.eventId === eventId || row.photos?.some((p) => p.eventId === eventId)));
		this.rows.change({ loaded: [{ page, rows }] });
		return hit && { page, key: keyOf(hit) };
	}

	/** The page a moment is in. */
	async moment(ts: number) {
		const page = await sdk.findPage({ roomId: this.room, ts });
		return page === null || page >= this.below ? undefined : page;
	}

	/** A message on any page that's here. */
	event(id: string): TEvent | undefined {
		for (const c of this.kept.values()) for (const i of c.items) if (i.kind === 'event' && i.id === id) return i;
		return undefined;
	}
	/** What the photo viewer goes through: the pages that are here, in order. */
	items(): TItem[] {
		return [...this.kept.values()].sort((a, b) => a.id - b.id).flatMap((c) => c.items);
	}

	destroy() {
		this.closed = true;
		untrack(() => this.stop?.());
	}
}
