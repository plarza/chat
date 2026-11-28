// Loads the matrix-rust-sdk wasm module once per worker.

import { uniffiInitAsync } from '#lib/sdk/index.web.ts';
import { initPlatform, LogLevel } from '#lib/sdk/index.web.ts';

let ready: Promise<void> | undefined;

export function loadSdk(): Promise<void> {
	ready ??= (async () => {
		const t = performance.now();
		await uniffiInitAsync();
		initPlatform(
			{
				logLevel: import.meta.env.DEV ? LogLevel.Info : LogLevel.Warn,
				traceLogPacks: [],
				extraTargets: [],
				writeToStdoutOrSystem: true,
				writeToFiles: undefined
			},
			true
		);
		console.info(`[sdk] loaded in ${Math.round(performance.now() - t)} ms`);
	})();
	return ready;
}

export * from '#lib/sdk/index.web.ts';
