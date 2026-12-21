/// <reference lib="webworker" />
// Connects every tab to the one engine. The engine needs OPFS's sync access handles for its
// store, which only a dedicated worker has, so it runs in one tab's worker: the tab holding the
// engine lock (bridge.ts). This SharedWorker, which every tab of this version shares, hands each
// tab a MessagePort to it, and hands out new ones when another tab takes the engine over.

import type { ToBroker, FromBroker } from '#lib/protocol.ts';

declare const self: SharedWorkerGlobalScope;

const tabs = new Map<string, MessagePort>();
let leader: string | undefined;

function send(port: MessagePort, msg: FromBroker, transfer: Transferable[] = []) {
	port.postMessage(msg, transfer);
}

/** A new channel between a tab and the engine. */
function issue(tabId: string) {
	const tab = tabs.get(tabId);
	const engine = leader && tabs.get(leader);
	if (!tab || !engine) return;
	const { port1, port2 } = new MessageChannel();
	send(engine, { t: 'connect', tabId }, [port2]);
	send(tab, { t: 'port' }, [port1]);
}

self.onconnect = (ev: MessageEvent) => {
	const port = ev.ports[0];
	let mine = '';
	port.onmessage = (e: MessageEvent<ToBroker>) => {
		const msg = e.data;
		switch (msg.t) {
			case 'join':
				mine = msg.tabId;
				tabs.set(mine, port);
				// The tab holds a lock named after itself while it lives: getting it means it's gone.
				navigator.locks.request(`tab:${mine}`, () => {
					if (tabs.get(mine) === port) tabs.delete(mine);
					if (leader === mine) leader = undefined;
				});
				issue(mine);
				return;
			case 'leader':
				// This tab runs the engine now (the one before it closed, or its engine broke): every
				// tab gets a channel to it.
				leader = msg.tabId;
				for (const id of tabs.keys()) issue(id);
				return;
			case 'reconnect':
				return issue(msg.tabId);
			case 'respawn': {
				const engine = leader && tabs.get(leader);
				if (engine) send(engine, { t: 'respawn', reason: msg.reason });
				return;
			}
		}
	};
	port.start();
	send(port, { t: 'ready' });
};
