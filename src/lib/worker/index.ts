/// <reference lib="webworker" />
// The engine's host: a dedicated worker, run by the tab holding the engine lock (bridge.ts), as
// OPFS's sync access handles (the store) are only there. Every tab reaches it through a
// MessagePort the broker (broker.ts) hands it; the tab running it passes each one on here.

import type { FromEngine, ToEngine } from '#lib/protocol.ts';
import { broadcast, connect, whenAskedToRestart } from './hub';
import { boot } from './session';
import './rooms';
import './timeline';
import './social';
import './crypto';
import './calls';
import './api';
import './notify';

declare const self: DedicatedWorkerGlobalScope;

// A wasm trap or a Rust panic leaves the engine unusable: memory may be corrupt, and locks taken at
// the time stay taken (wasm doesn't unwind). Rather than sit there dead, say so and close: the tab
// running it starts another, which restores the session.
let dead = false;
function fatal(reason: string) {
	if (dead) return;
	dead = true;
	console.error('[worker] fatal, restarting:', reason);
	broadcast({ t: 'fatal', reason });
	self.postMessage({ t: 'fatal', reason } satisfies FromEngine);
	setTimeout(() => self.close(), 50);
}
const isTrap = (e: unknown) => e instanceof WebAssembly.RuntimeError || (e instanceof Error && e.name === 'RuntimeError');
self.addEventListener('error', (e) => {
	if (isTrap(e.error) || /RuntimeError|unreachable|memory access out of bounds/.test(e.message)) fatal(e.message);
});
self.addEventListener('unhandledrejection', (e) => {
	if (isTrap(e.reason)) fatal(String(e.reason));
});
const consoleError = console.error.bind(console);
console.error = (...args: unknown[]) => {
	consoleError(...args);
	const first = typeof args[0] === 'string' ? args[0] : '';
	if (first.startsWith('panicked at') || args.some(isTrap)) fatal(first.split('\n').slice(0, 2).join(' ') || String(args.find(isTrap)));
};

whenAskedToRestart((reason) => fatal(`a tab asked: ${reason}`));

void boot().catch((e) => console.error('[worker] boot failed', e));

self.onmessage = (ev: MessageEvent<ToEngine>) => {
	if (ev.data.t === 'connect' && ev.ports[0]) connect(ev.ports[0]);
};
