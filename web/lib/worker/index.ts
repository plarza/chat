/// <reference lib="webworker" />
// The engine's worker: a dedicated one, run by one tab, as OPFS's sync access handles (the store)
// are only there. Every tab reaches it, and another takes over when that tab closes: @aza/store's
// `Link` in the tabs (../client/bridge.ts) and `serve` here see to both.

import { serve, type Source } from '#store/serve';
import { isList } from '#lib/client/rows.ts';
import { local, methods } from './topics';
import { boot, call, ctx, list, settle, signedIn, watch, workerName } from './session';
import './calls';
import './api';
import './media';
import './notify';
import { rawTopic } from './raw';

// A trap leaves the engine unusable: memory may be damaged, and locks taken at the time stay taken
// (WebAssembly doesn't unwind). Said as an uncaught error, which has the tab start another worker.
let dead = false;
function fatal(error: unknown) {
	if (dead) return;
	dead = true;
	setTimeout(() => {
		throw error;
	});
}
const isTrap = (e: unknown) => e instanceof WebAssembly.RuntimeError;
self.addEventListener('unhandledrejection', (e) => {
	if (isTrap(e.reason)) fatal(e.reason);
});

/** Asked for before there's an account, or whoever's it is. */
const PUBLIC = new Set(['discover', 'startOAuth', 'finishOAuth', 'abortOAuth', 'loginPassword', 'logout', 'tabFocus', 'ping', 'asked']);
/** Done again they'd do something else: a reaction would come off, a second chat be made. */
const ONCE = new Set(['react', 'createRoom', 'forward', 'enableRecovery', 'resetRecoveryKey', 'resetIdentity', 'confirmIdentityReset', 'startSas', 'joinCall', 'signalCall', 'finishOAuth', 'loginPassword']);

serve(workerName, async () => {
	void boot();
	return {
		kept: true,
		async call(method, { arg, device }: { arg: unknown; device?: string }, tab, _n, again) {
			// Asked of a worker that's gone, which may have done it.
			if (again && (ONCE.has(method) || (method === 'asked' && (ONCE.has((arg as { method: string }).method) || ONCE.has((arg as { arg?: { method: string } }).arg?.method ?? ''))))) throw new Error('The connection to the client restarted');
			if (!PUBLIC.has(method)) {
				await signedIn();
				// Asked for another account, before a worker that broke and a sign-in since.
				if (device && device !== `${ctx.userId} ${ctx.client?.deviceId()}`) throw new Error('Sign in to continue');
			}
			try {
				const own = methods.get(method);
				return own ? await own(arg, tab) : isList(method) ? await list(method, arg) : await call(method, arg);
			} catch (e) {
				if (isTrap(e)) fatal(e);
				throw e;
			}
		},
		live(topic: string): Source {
			return local(topic) ?? rawTopic(topic) ?? watch(topic);
		},
		settle
	};
});
