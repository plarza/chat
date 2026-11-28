/// <reference lib="webworker" />

// The app's own files, kept by the browser so a visit starts without the network: the page and
// its code come from here, and only what's new (messages) is fetched. A visitor far from the
// server saves a round trip or two before anything shows, every time.
//
// - Only the app's code is kept. The SDK's wasm (21 MB) and Element Call stay in the HTTP cache,
//   which serves them just as fast and lets the browser keep the compiled wasm.
// - A new version installs in the background and serves the next visit. The last few versions'
//   files stay, so a tab still on an older one can load the code it needs.
// - The front door asks who you are (Authelia) before it serves the app. Each visit checks the
//   page through the network as well; if the front door wants a sign-in, this worker removes
//   itself and its files, so the next visit goes through it.

import { self } from '$app/service-worker';
import { immutable } from '$app/manifest';
import { version } from '$app/env';

const PREFIX = 'chat-app-';
const CACHE = `${PREFIX}${version}`;
const VERSIONS_KEPT = 3;
/**
 * The app's code. Not the wasm, which is large and has a cache of its own, nor the fonts: the
 * browser fetches only the subsets a page uses, and fetching all of them here would compete with
 * a first visit's download of the SDK.
 */
const APP = immutable.map((f) => `/${f.path.replace(/^\//, '')}`).filter((f) => !/\.(wasm|woff2?)$/.test(f));
const SHELL = '/';

self.addEventListener('install', (event) => {
	event.waitUntil(
		(async () => {
			const cache = await caches.open(CACHE);
			await cache.addAll([...APP, SHELL]);
			await self.skipWaiting();
		})()
	);
});

self.addEventListener('activate', (event) => {
	event.waitUntil(
		(async () => {
			// Newest first, by when each version was installed.
			const mine = (await caches.keys()).filter((k) => k.startsWith(PREFIX) && k !== CACHE);
			const stamped = await Promise.all(
				mine.map(async (k) => {
					const res = await (await caches.open(k)).match(SHELL);
					return { k, at: Date.parse(res?.headers.get('date') ?? '') || 0 };
				})
			);
			stamped.sort((a, b) => b.at - a.at);
			for (const { k } of stamped.slice(VERSIONS_KEPT - 1)) await caches.delete(k);
			await self.clients.claim();
		})()
	);
});

/** The front door wants a sign-in: stop serving the app from here. */
async function signedOut() {
	for (const k of await caches.keys()) if (k.startsWith(PREFIX)) await caches.delete(k);
	await self.registration.unregister();
}

self.addEventListener('fetch', (event) => {
	const req = event.request;
	if (req.method !== 'GET') return;
	const url = new URL(req.url);
	if (url.origin !== self.location.origin) return;

	// The app's own pages only: Element Call (in an iframe, under /element-call/) is a page of its own.
	if (req.mode === 'navigate' && !url.pathname.startsWith('/element-call/')) {
		event.respondWith(
			(async () => {
				const shell = await (await caches.open(CACHE)).match(SHELL);
				// Through the network as well: is the front door still letting this visitor in?
				const check = fetch(SHELL, { cache: 'no-store', redirect: 'manual', credentials: 'same-origin' })
					.then(async (res) => {
						if (res.type === 'opaqueredirect' || res.status === 401 || res.status === 403) await signedOut();
						return res;
					})
					.catch(() => undefined);
				if (shell) {
					event.waitUntil(check);
					return shell;
				}
				const res = await check;
				return res && res.type !== 'opaqueredirect' ? res : fetch(req);
			})()
		);
		return;
	}

	if (APP.includes(url.pathname)) {
		// Any kept version: files are named by their contents, so a match is the right file.
		event.respondWith(caches.match(url.pathname).then((hit) => hit ?? fetch(req)));
	}
});
