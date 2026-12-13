import type { Row } from './timeline-rows';

export const keyOf = (row: Row) => 'run' in row ? row.id : row.item.id;

export type Anchor = { id: string; offset: number };
type Slice = { row: Row; gap: number };

function estimate(row: Row) {
	if ('run' in row) return 28;
	if (row.item.kind === 'start') return 0;
	if (row.item.kind !== 'event') return 40;
	if (row.item.content.type === 'media') return 240;
	if (row.item.content.type === 'notice') return 28;
	return row.grouped ? 28 : 68;
}

/** The layout's coordinates start at the list, below the history spinner. The
 * anchor is a row identity plus its distance from the viewport, so neither
 * prepending rows nor replacing estimates above it changes what is on screen. */
export class Viewport {
	// Fenwick tree of row heights. Loading an image changes one path, even
	// in a conversation with tens of thousands of already loaded messages.
	private readonly tree: Float64Array;
	readonly index = new Map<string, number>();
	readonly count: number;
	constructor(readonly rows: Row[], heights: WeakMap<Row, number>) {
		this.tree = new Float64Array(rows.length + 1);
		let count = 0;
		for (let i = 0; i < rows.length; i++) {
			const row = rows[i];
			this.index.set(keyOf(row), i);
			const slot = i + 1;
			this.tree[slot] += heights.get(row) ?? estimate(row);
			const parent = slot + (slot & -slot);
			if (parent < this.tree.length) this.tree[parent] += this.tree[slot];
			if ('item' in row && row.item.kind === 'event' && !['notice', 'call'].includes(row.item.content.type)) count++;
		}
		this.count = count;
	}

	private offset(index: number) {
		let y = 0;
		for (let i = index; i > 0; i -= i & -i) y += this.tree[i];
		return y;
	}

	resize(row: Row, height: number) {
		const index = this.index.get(keyOf(row));
		if (index === undefined || this.rows[index] !== row || !Number.isFinite(height) || height < 0) return false;
		const delta = height - (this.offset(index + 1) - this.offset(index));
		if (!delta) return false;
		for (let i = index + 1; i < this.tree.length; i += i & -i) this.tree[i] += delta;
		return true;
	}

	private at(y: number) {
		let index = 0;
		for (let bit = 1 << (31 - Math.clz32(this.rows.length)); bit > 0; bit >>>= 1) {
			const next = index + bit;
			if (next < this.tree.length && this.tree[next] <= y) {
				index = next;
				y -= this.tree[next];
			}
		}
		return index;
	}

	anchor(y: number): Anchor | undefined {
		const i = Math.min(this.at(y), this.rows.length - 1);
		if (i >= 0) return { id: keyOf(this.rows[i]), offset: this.offset(i) - y };
		return undefined;
	}

	// Keep individual interactive rows (playing media, focus, text selection)
	// mounted even if thousands of other messages separate them from the view.
	window(anchor: Anchor | undefined, height: number, keep: readonly string[]) {
		const n = this.rows.length;
		const i = anchor && this.index.get(anchor.id);
		const y = anchor && i !== undefined ? this.offset(i) - anchor.offset : this.offset(n) - height;
		const buffer = Math.max(640, height);
		const from = n <= 60 ? 0 : this.at(y - buffer);
		const to = n <= 60 ? n : Math.min(n, this.at(y + height + buffer) + 1);
		const slots: Slice[] = [];
		let end = 0;
		const add = (k: number) => {
			if (k < end) return;
			slots.push({ row: this.rows[k], gap: end === k ? 0 : this.offset(k) - this.offset(end) });
			end = k + 1;
		};
		const pinned = keep.map((key) => this.index.get(key)).filter((at): at is number => at !== undefined).sort((a, b) => a - b);
		for (const k of pinned) if (k < from) add(k);
		for (let k = from; k < to; k++) add(k);
		for (const k of pinned) if (k >= to) add(k);
		return { slots, below: this.offset(n) - this.offset(end) };
	}
}
