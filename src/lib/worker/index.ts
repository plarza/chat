/// <reference lib="webworker" />
// The SDK host. Runs as a SharedWorker so every tab shares one client, one sync loop and one
// IndexedDB crypto store (two clients on the same crypto store corrupt it).
//
// Where SharedWorker is missing (Chrome on Android), the UI runs this as a dedicated Worker
// behind a Web Lock, so still only one client exists per origin.

import { connect } from './hub';
import { boot } from './session';
import './rooms';
import './timeline';
import './social';
import './crypto';
import './calls';
import './api';
import './notify';

declare const self: SharedWorkerGlobalScope & DedicatedWorkerGlobalScope;

const booted = boot().catch((e) => console.error('[worker] boot failed', e));
void booted;

if ('onconnect' in self) {
	(self as SharedWorkerGlobalScope).onconnect = (ev: MessageEvent) => connect(ev.ports[0]);
} else {
	connect(self as DedicatedWorkerGlobalScope);
}
