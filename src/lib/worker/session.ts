// The signed-in account: sign-in (OAuth 2.0 with dynamic client registration, password as a
// fallback), restoring the session, and signing out. The engine (sdk/) does the rest: it
// syncs, keeps the store, and tells the UI what changed through `route` below.

import type { LoginDetails, SessionState } from '#lib/protocol.ts';
import { broadcast, emit, errorMessage, handle } from './hub';
import { deleteDatabase, kv } from './kv';
import { adoptSession, Client, deleteStores, discover, finishOAuth, abortOAuth, loadEngine, loginPassword, startOAuth } from './engine';

/** What the worker keeps of an account: its store, and the key that opens it. */
interface Stored {
	v: 2;
	storeName: string;
	/** The store's key, base64 (32 bytes). */
	key: string;
	/** A session taken over from the previous engine: its crypto store's passphrase. */
	passphrase?: string;
}
/** How the previous engine (matrix-rust-sdk) kept it. */
interface Legacy {
	session: Record<string, unknown>;
	storeName: string;
	passphrase: string;
}

export const ctx: { client?: Client; userId?: string } = {};

let state: SessionState = { status: 'booting', sync: 'idle', syncing: false };
const onReady: ((client: Client) => void | Promise<void>)[] = [];
const onStop: (() => void)[] = [];
/** Topics the engine speaks on, and who listens: (topic prefix) → handler. */
const routes = new Map<string, (topic: string, kind: string, data: any) => void>();

/** Run when a client is signed in and syncing (after restore or sign-in). */
export function whenReady(fn: (client: Client) => void | Promise<void>) {
	onReady.push(fn);
}
/** Run when the client stops (sign-out). */
export function whenStopped(fn: () => void) {
	onStop.push(fn);
}
/** Handle what the engine says on topics starting `prefix:` (or named `prefix`). */
export function route(prefix: string, fn: (topic: string, kind: string, data: any) => void) {
	routes.set(prefix, fn);
}

function setState(patch: Partial<SessionState>) {
	state = { ...state, ...patch };
	emit('session', state);
}

export function requireClient(): Client {
	if (!ctx.client) throw new Error('Not signed in');
	return ctx.client;
}

/** A request to the engine, by the protocol's name for it. */
export async function call<T = unknown>(method: string, arg?: unknown): Promise<T> {
	const out = await requireClient().call(method, arg === undefined ? '' : JSON.stringify(arg));
	return out ? (JSON.parse(out) as T) : (undefined as T);
}

let current: Stored | undefined;
/** The signed-in account's store, for the worker's other stores. */
export const currentStore = () => (current ? { storeName: current.storeName, key: current.key } : undefined);

const b64 = (b: Uint8Array) => btoa(String.fromCharCode(...b));
const unb64 = (s: string) => Uint8Array.from(atob(s), (c) => c.charCodeAt(0));
async function sha256(s: string) {
	return new Uint8Array(await crypto.subtle.digest('SHA-256', new TextEncoder().encode(s)));
}

/** What the engine says: every topic goes to its module, or straight to the UI. */
function onEngine(topic: string, kind: string, json: string) {
	const data = JSON.parse(json);
	if (topic === 'session') {
		const { status, error, ...rest } = data as SessionState;
		return setState({ ...rest, status: status === 'error' ? 'error' : 'ready', error: error ?? undefined });
	}
	if (topic === 'signedOut') return void signOut(false, !!data.soft);
	const prefix = topic.split(':')[0];
	const r = routes.get(prefix);
	if (r) return r(topic, kind, data);
	emit(topic, data, { snapshot: kind === 'snapshot' });
}

/**
 * One client per store, whatever its version. A SharedWorker is shared per script URL, so after a
 * deploy an old tab's worker and a new tab's would both open the store, which corrupts it: the
 * newer one waits, and the older one stops its client, lets go and has its tabs reload onto the
 * newer one. It lets go at once rather than when its tabs have gone: one that's frozen in the
 * background, or under someone's eyes (it reloads once it's hidden), would keep the new tab waiting
 * on its remembered chats for as long as it stayed.
 */
let handedOver = false;
/** Waited this long for the store, its holder is stuck (frozen, or its SDK hung): it's taken. */
const TAKE_AFTER = 10_000;
function holdStore(): Promise<void> {
	const channel = new BroadcastChannel('matrix-store');
	channel.postMessage(self.location.href);
	return new Promise((held) => {
		let got = false;
		const waiting = new AbortController();
		const take = (opts: LockOptions) =>
			navigator.locks
				.request('matrix-store', opts, () => {
					got = true;
					return hold();
				})
				.catch(() => {
					// Taken from this worker by a newer one that found it stuck: it mustn't touch
					// the store again, so it goes, and its tabs start over on the one that has it.
					if (!got || handedOver) return;
					handedOver = true;
					channel.close();
					console.warn('[session] another worker took the store');
					broadcast({ t: 'reload' });
					setState({ status: 'error', sync: 'idle', syncing: false, error: 'Chat was updated in another tab. Reload this one to carry on.' });
					setTimeout(() => self.close(), 100);
				});
		void take({ signal: waiting.signal });
		setTimeout(() => {
			if (got) return;
			console.warn('[session] the store is still held by a worker that doesn’t let go: taking it');
			waiting.abort();
			void take({ steal: true });
		}, TAKE_AFTER);
		const hold = () =>
			new Promise<void>((letGo) => {
				channel.onmessage = (e) => {
					if (e.data === self.location.href || handedOver) return;
					handedOver = true;
					channel.close();
					broadcast({ t: 'reload' });
					// Not for longer than a moment: a stop that hangs mustn't keep the newer one waiting.
					void Promise.race([stopClient(), new Promise((r) => setTimeout(r, 3000))]).finally(() => {
						setState({ status: 'error', sync: 'idle', syncing: false, error: 'Chat was updated in another tab. Reload this one to carry on.' });
						letGo();
					});
				};
				held();
			});
	});
}

export async function boot() {
	emit('session', state);
	await holdStore();
	// The engine is most of what a first visit downloads. Someone signed out can read the sign-in
	// screen while it arrives (signing in waits for it), so only a stored session waits here.
	const engine = loadEngine();
	engine.catch(() => {});
	const stored = await kv.get<Stored | Legacy>('session');
	if (!stored) return setState({ status: 'signedOut' });
	const legacy = 'session' in stored ? stored : undefined;
	setState({
		status: 'restoring',
		userId: legacy ? String(legacy.session.userId) : undefined,
		homeserver: legacy ? String(legacy.session.homeserverUrl) : undefined
	});
	try {
		await engine;
	} catch (e) {
		return setState({ status: 'error', error: errorMessage(e) });
	}
	try {
		let s: Stored;
		if (legacy) {
			// The previous engine's session: the same device, its keys in the same crypto store.
			await adoptSession(JSON.stringify(legacy.session));
			s = { v: 2, storeName: legacy.storeName, key: b64(await sha256(legacy.passphrase)), passphrase: legacy.passphrase };
		} else s = stored as Stored;
		const client = await open(s);
		if (legacy) {
			await kv.set('session', s);
			// Its other stores the engine doesn't read: rebuilt by sync.
			for (const part of ['matrix-sdk-state', 'matrix-sdk-event-cache', 'matrix-sdk-media']) void deleteDatabase(`${s.storeName}::${part}`);
		}
		await start(client);
	} catch (e) {
		// The store holds the only copy of this device's keys: it stays, and the next start tries
		// again. Signing in afresh replaces it (signedIn).
		console.error('[session] restore failed', e);
		current = undefined;
		setState({ status: 'error', error: errorMessage(e) });
	}
}

async function open(s: Stored): Promise<Client> {
	current = s;
	return Client.open(s.storeName, unb64(s.key), s.passphrase, onEngine);
}

// ---------------------------------------------------------------------------------------------
// Sign-in
// ---------------------------------------------------------------------------------------------

handle('discover', async (server: string): Promise<LoginDetails> => {
	await loadEngine();
	try {
		return JSON.parse(await discover(server.trim()));
	} catch (e) {
		throw new Error(errorMessage(e) || `No Matrix server at ${server}`);
	}
});

handle('startOAuth', async (a: { redirectUri: string; clientUri: string; clientName: string; logoUri?: string }) => ({
	url: await startOAuth(a.redirectUri, a.clientUri, a.clientName, a.logoUri)
}));

handle('finishOAuth', async (callbackUrl: string) => {
	await finishOAuth(callbackUrl);
	await signedIn();
});

handle('abortOAuth', () => abortOAuth());

handle('loginPassword', async (a: { username: string; password: string; deviceName: string }) => {
	await loginPassword(a.username, a.password, a.deviceName);
	await signedIn();
});

async function signedIn() {
	const s: Stored = { v: 2, storeName: `chat-${crypto.randomUUID()}`, key: b64(crypto.getRandomValues(new Uint8Array(32))) };
	const old = await kv.get<Stored | Legacy>('session');
	if (ctx.client) await stopClient();
	await kv.set('session', s);
	if (old) await wipe(old.storeName);
	await start(await open(s));
}

// ---------------------------------------------------------------------------------------------
// Running
// ---------------------------------------------------------------------------------------------

// Back online, or awake after a sleep (a timer that fires far later than asked is how a worker
// sees one): sync goes again at once rather than wait out a long-poll that died.
self.addEventListener('online', () => ctx.client?.wake());
let tick = Date.now();
setInterval(() => {
	const now = Date.now();
	if (now - tick > 60_000) ctx.client?.wake();
	tick = now;
}, 10_000);

async function start(client: Client) {
	// Handed to a newer version while this one was restoring: it mustn't touch the store now.
	if (handedOver) return client.close();
	ctx.client = client;
	ctx.userId = client.userId();
	setState({ status: 'ready', userId: ctx.userId, deviceId: client.deviceId(), homeserver: client.homeserver(), error: undefined });
	for (const fn of onReady) {
		try {
			await fn(client);
		} catch (e) {
			console.error('[session] ready hook failed', e);
		}
	}
}

/** Every store an account had: the engine's, and the previous engine's. */
async function wipe(storeName: string) {
	await deleteStores(storeName).catch(() => {});
	const dbs = (await indexedDB.databases?.()) ?? [];
	await Promise.all(dbs.filter((d) => d.name?.startsWith(storeName)).map((d) => deleteDatabase(d.name!)));
}

/** Stops the client, and lets go of its store. */
async function stopClient() {
	for (const fn of onStop) {
		try {
			fn();
		} catch {}
	}
	try {
		ctx.client?.close();
	} catch {}
	ctx.client = ctx.userId = undefined;
	current = undefined;
}

/** A soft logout keeps the store and its keys: the device still exists, only the token went. */
async function signOut(callServer: boolean, soft = false) {
	const client = ctx.client;
	const stored = current;
	if (callServer && client && stored) {
		for (const fn of onStop) {
			try {
				fn();
			} catch {}
		}
		try {
			await client.logout(stored.storeName);
		} catch (e) {
			console.warn('[session] server logout failed', e);
		}
		ctx.client = ctx.userId = undefined;
		current = undefined;
	} else await stopClient();
	if (soft) return setState({ status: 'error', error: 'Your server signed you out. Sign in again.' });
	await kv.del('session');
	if (stored) await wipe(stored.storeName);
	state = { status: 'signedOut', sync: 'idle', syncing: false };
	emit('session', state);
}

handle('logout', () => signOut(true));

handle('accountUrl', () => call('accountUrl'));
handle('setDisplayName', (name: string) => call('setDisplayName', name));
handle('setAvatar', async (a: { data: ArrayBuffer; mimetype: string }) => {
	const url = await requireClient().uploadMedia(new Uint8Array(a.data), a.mimetype);
	await call('setAvatarUrl', { url });
});

// Privacy choices, in account data so every device follows them (Settings → Security).
export async function privacy(): Promise<{ readReceipts?: boolean; typing?: boolean; presence?: boolean }> {
	try {
		return ((await call('getAccountData', 'network.aza.chat.privacy')) as never) ?? {};
	} catch {
		return {};
	}
}

// Your own presence. Any tab you're using says so (at most every half minute); you're online
// while one has been used in the last five minutes, and away after. Turned off in Privacy: offline.
const AWAY_AFTER = 5 * 60_000;
let lastActive = 0;
let sentPresence: string | undefined;
/**
 * Not before then: a failed update (servers allow one every ten seconds, and your other devices
 * send theirs too) waits that out, rather than going again with every click and being refused.
 */
let presenceRetryAt = 0;
async function applyPresence() {
	if (!ctx.client || Date.now() < presenceRetryAt) return;
	const want = (await privacy()).presence === false ? 'offline' : Date.now() - lastActive < AWAY_AFTER ? 'online' : 'unavailable';
	if (want === sentPresence) return;
	sentPresence = want;
	await call('setPresence', want).catch(() => {
		sentPresence = undefined;
		presenceRetryAt = Date.now() + 10_000;
	});
}
setInterval(() => void applyPresence(), 30_000);
whenStopped(() => {
	sentPresence = undefined;
	presenceRetryAt = 0;
	lastActive = 0;
});
handle('presenceActive', async () => {
	lastActive = Date.now();
	await applyPresence();
});
/** Privacy changed: apply it now, whatever was sent last. */
handle('presenceRefresh', async () => {
	sentPresence = undefined;
	await applyPresence();
});

handle('getAccountData', (type: string) => call('getAccountData', type));
handle('setAccountData', (a: { type: string; content: unknown }) => call('setAccountData', a));
