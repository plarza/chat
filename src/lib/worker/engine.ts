// The engine (sdk/, Rust compiled to wasm), loaded once per worker.

import init from '#lib/engine/engine.js';
import wasm from '#lib/engine/engine_bg.wasm?url';

let ready: Promise<void> | undefined;

export function loadEngine(): Promise<void> {
	ready ??= (async () => {
		const t = performance.now();
		await init({ module_or_path: wasm });
		console.info(`[engine] loaded in ${Math.round(performance.now() - t)} ms`);
	})();
	return ready;
}

export * from '#lib/engine/engine.js';
