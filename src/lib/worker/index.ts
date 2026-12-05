/// <reference lib="webworker" />
// The SDK host. Runs as a SharedWorker so every tab shares one client, one sync loop and one
// IndexedDB crypto store (two clients on the same crypto store corrupt it).
//
// Where SharedWorker is missing (Chrome on Android), the UI runs this as a dedicated Worker
// behind a Web Lock, so still only one client exists per origin.

import { broadcast, connect, whenAskedToRestart } from './hub';
import { boot } from './session';
import './rooms';
import './timeline';
import './social';
import './crypto';
import './calls';
import './api';
import './notify';
import './search';

declare const self: SharedWorkerGlobalScope & DedicatedWorkerGlobalScope;

// A wasm trap or a Rust panic leaves the SDK unusable: memory may be corrupt, and locks taken at
// the time stay taken (wasm doesn't unwind). Rather than sit there dead until every tab is
// closed, say so, and close: the tabs start a fresh worker, which restores the session.
// (The one that was common, a room list freed under the SDK's feet, is fixed in rooms.ts.)
let dead = false;
function fatal(reason: string) {
	if (dead) return;
	dead = true;
	console.error('[worker] fatal, restarting:', reason);
	// Workers are named matrix, matrix:1, matrix:2…: the tabs agree on the next one.
	broadcast({ t: 'fatal', reason, generation: Number(self.name.split(':')[1] ?? '0') + 1 });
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

const booted = boot().catch((e) => console.error('[worker] boot failed', e));
void booted;

if ('onconnect' in self) {
	(self as SharedWorkerGlobalScope).onconnect = (ev: MessageEvent) => connect(ev.ports[0]);
} else {
	connect(self as DedicatedWorkerGlobalScope);
}
