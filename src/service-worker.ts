/// <reference lib="webworker" />

// There's no service worker any more; this removes the one that shipped briefly. Browsers keep
// running an installed worker until a new version at its address replaces it, so this is that
// version: it clears what the old one kept and unregisters itself. The app no longer registers
// one (vite.config.ts).
//
// Why not keep one: it served the app's code from its cache, saving a visitor 300 ms away a round
// trip before the app painted. But measured, it kept its process alive alongside the app, and
// after a quick close and reopen that process held a few hundred MB the SDK's old worker had
// used; Chrome's static routes didn't let it go idle. Painting from what the device remembers
// (client/cache.ts) does most of the job without it.

import { self } from '$app/service-worker';

self.addEventListener('install', () => void self.skipWaiting());

self.addEventListener('activate', (event) => {
	event.waitUntil(
		(async () => {
			for (const k of await caches.keys()) if (k.startsWith('chat-app-')) await caches.delete(k);
			await self.registration.unregister();
		})()
	);
});
