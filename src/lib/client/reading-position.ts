import type { Anchor, Viewport } from './viewport';

export type Position =
	| { mode: 'latest' }
	| { mode: 'reading'; row: Anchor }
	| { mode: 'jump'; id: string; row: string; serial: number };

// Scroll offsets are transient. Only use them to identify reader motion or
// to translate a row's measured position into a local scroll correction.
export class ReadingPosition {
	private written?: number;

	moved(box: HTMLElement) {
		if (this.written === undefined) return false;
		// Removing a spacer can clamp scrollTop before 'scroll' is delivered.
		const limit = Math.max(0, box.scrollHeight - box.clientHeight);
		const actual = Math.max(0, Math.min(limit, box.scrollTop));
		return Math.abs(actual - Math.min(limit, this.written)) >= 1;
	}

	capture(box: HTMLElement, list: HTMLElement, index: Viewport, live: boolean): Position | undefined {
		this.written = Math.max(0, box.scrollTop);
		if (live && box.scrollHeight - box.clientHeight - box.scrollTop < 2) return { mode: 'latest' };
		const top = box.getBoundingClientRect().top;
		// Include the spacers. A scrollbar drag can move entirely past the
		// mounted rows between two consecutive events.
		const nodes = list.children;
		let lo = 0, hi = nodes.length;
		while (lo < hi) {
			const i = (lo + hi) >>> 1;
			if (nodes[i].getBoundingClientRect().bottom <= top) lo = i + 1;
			else hi = i;
		}
		const el = nodes[lo] as HTMLElement | undefined;
		const row = el?.dataset.row
			? { id: el.dataset.row, offset: el.getBoundingClientRect().top - top }
			: index.anchor(top - list.getBoundingClientRect().top);
		return row ? { mode: 'reading', row } : undefined;
	}

	place(box: HTMLElement, list: HTMLElement, position: Position) {
		let delta: number;
		let target: HTMLElement | null = null;
		if (position.mode === 'latest') {
			delta = box.scrollHeight - box.clientHeight - box.scrollTop;
		} else {
			const jumping = position.mode === 'jump';
			const selector = jumping ? 'data-event-id' : 'data-row';
			const id = jumping ? position.id : position.row.id;
			target = list.querySelector<HTMLElement>('[' + selector + '="' + CSS.escape(id) + '"]');
			if (!target) return;
			const rect = target.getBoundingClientRect();
			const offset = jumping ? (box.clientHeight - rect.height) / 2 : position.row.offset;
			delta = rect.top - box.getBoundingClientRect().top - offset;
		}
		if (Math.abs(delta) >= 1) box.scrollTop += delta;
		this.written = Math.max(0, box.scrollTop);
		return target;
	}
}
