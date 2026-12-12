import { sdk } from './bridge.ts';
import { canStage, previewOf, stagePreview } from './cache.ts';
import { rooms } from './rooms.svelte.ts';

// One idle read at a time. Replacing the visible set cancels the remainder.
// Browsers without idle callbacks still get the explicit pointer-intent path.
export function prepareNearby(visible: Set<string>) {
	if (import.meta.env.VITE_DEMO === '1' || typeof requestIdleCallback !== 'function') return;
	const candidates = [...visible].slice(0, 30);
	let position = 0;
	let closed = false;
	let reading = false;
	let idle: number | undefined;
	function schedule() {
		if (closed || reading || idle !== undefined || document.hidden || position >= candidates.length || !canStage()) return;
		idle = requestIdleCallback(() => {
			idle = undefined;
			if (closed || document.hidden) return;
			while (position < candidates.length && canStage()) {
				const id = candidates[position++];
				const row = rooms.live.get(id);
				if (!row?.latest || row.isSpace || row.membership !== 'joined' || previewOf(id)) continue;
				reading = true;
				void sdk.roomPreview(id).then((items) => {
					if (!closed && rooms.live.get(id) === row) stagePreview(id, items);
				}).catch(() => {}).finally(() => { reading = false; schedule(); });
				return;
			}
		});
	}
	document.addEventListener('visibilitychange', schedule);
	schedule();
	return () => {
		closed = true;
		document.removeEventListener('visibilitychange', schedule);
		if (idle !== undefined) cancelIdleCallback(idle);
	};
}
