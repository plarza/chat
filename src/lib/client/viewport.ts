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
	private readonly offsets: Float64Array;
	readonly index = new Map<string, number>();
	readonly count: number;
	constructor(readonly rows: Row[], heights: WeakMap<Row, number>) {
		this.offsets = new Float64Array(rows.length + 1);
		let count = 0;
		for (let i = 0; i < rows.length; i++) {
			const row = rows[i];
			this.index.set(keyOf(row), i);
			this.offsets[i + 1] = this.offsets[i] + (heights.get(row) ?? estimate(row));
			if ('item' in row && row.item.kind === 'event' && !['notice', 'call'].includes(row.item.content.type)) count++;
		}
		this.count = count;
	}

	private at(y: number) {
		let lo = 0, hi = this.rows.length;
		while (lo < hi) {
			const mid = (lo + hi) >>> 1;
			if (this.offsets[mid + 1] <= y) lo = mid + 1;
			else hi = mid;
		}
		return lo;
	}

	anchor(y: number): Anchor | undefined {
		const i = Math.min(this.at(y), this.rows.length - 1);
		if (i >= 0) return { id: keyOf(this.rows[i]), offset: this.offsets[i] - y };
		return undefined;
	}

	// Keep individual interactive rows (playing media, focus, text selection)
	// mounted even if thousands of other messages separate them from the view.
	window(anchor: Anchor | undefined, height: number, keep: readonly string[]) {
		const n = this.rows.length;
		const i = anchor && this.index.get(anchor.id);
		const y = anchor && i !== undefined ? this.offsets[i] - anchor.offset : this.offsets[n] - height;
		const buffer = Math.max(640, height);
		const from = n <= 60 ? 0 : this.at(y - buffer);
		const to = n <= 60 ? n : Math.min(n, this.at(y + height + buffer) + 1);
		const slots: Slice[] = [];
		let end = 0;
		const add = (k: number) => {
			if (k < end) return;
			slots.push({ row: this.rows[k], gap: this.offsets[k] - this.offsets[end] });
			end = k + 1;
		};
		const pinned = keep.map((key) => this.index.get(key)).filter((at): at is number => at !== undefined).sort((a, b) => a - b);
		for (const k of pinned) if (k < from) add(k);
		for (let k = from; k < to; k++) add(k);
		for (const k of pinned) if (k >= to) add(k);
		return { slots, below: this.offsets[n] - this.offsets[end] };
	}
}
