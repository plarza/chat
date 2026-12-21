// The signed-in account: sign-in (OAuth 2.0 with dynamic client registration, password as a
// fallback), restoring the session, and signing out. The engine (sdk/) does the rest: it
// syncs, keeps the store, and tells the UI what changed through `route` below.

import { expiredLogin, type LoginDetails, type SessionState, type SyncedSettings } from '#lib/protocol.ts';
import { broadcast, emit, errorMessage, handle, resetStreams, setSnapshot } from './hub';
import { deleteDatabase, kv } from './kv';
import { Client, deleteStores, discover, finishOAuth, abortOAuth, loadEngine, loginPassword, startOAuth } from './engine';

/** What the worker keeps of an account: its store, and the key that opens it. */
interface Stored {
	v: 2;
	storeName: string;
	/** The store's key, base64 (32 bytes). */
	key: string;
}

export const ctx: { client?: Client; userId?: string } = {};

let state: SessionState = { status: 'booting', sync: 'idle', syncing: false };
const onStop: (() => void)[] = [];
/** Topics the engine speaks on, and who listens: (topic prefix) → handler. */
const routes = new Map<string, (topic: string, kind: string, data: any) => void>();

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

const b64 = (b: Uint8Array) => btoa(String.fromCharCode(...b));
const unb64 = (s: string) => Uint8Array.from(atob(s), (c) => c.charCodeAt(0));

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
 * One client per store, whatever its version. Each version's tabs run their own engine, so after a
 * deploy an old tab's engine and a new tab's would both open the store, which corrupts it: the
 * newer one waits, and the older one stops its client, lets go and has its tabs reload onto the
 * newer one. It lets go at once rather than when its tabs have gone: one that's frozen in the
 * background, or under someone's eyes (it reloads once it's hidden), would keep the new tab waiting
 * on its remembered chats for as long as it stayed.
 */
let handedOver = false;
/** Waited this long for the store, its holder is stuck (frozen, or its engine hung): it's taken. */
const TAKE_AFTER = 10_000;
/**
 * This engine has the store: everything that opens or deletes one waits for it (signing in
 * included, which the sign-in screen allows while the engine starts). Until then the engine
 * before it, of this tab's last load or another version, may still hold its files.
 */
let held: Promise<void> | undefined;
const storeHeld = () => (held ??= holdStore());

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
					// Its engine stops at once: one left running would refresh with tokens the
					// other has already replaced, and the server ends the session for that.
					void stopClient();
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

// Only a committed generation can deliver into the current account. Buffer
// startup emissions until the JS client and its encrypted store are both ready.
let generation = 0;
let serial = Promise.resolve();
function exclusive<T>(action: () => Promise<T>): Promise<T> {
	const next = serial.then(action, action);
	serial = next.then(() => {}, () => {});
	return next;
}

async function activate(store: Stored, fresh: boolean) {
	if (handedOver) throw new Error('Chat was updated. Reload to continue.');
	const token = ++generation;
	const startup: [string, string, string][] = [];
	let live = false;
	const client = await Client.open(store.storeName, unb64(store.key), (topic: string, kind: string, json: string) => {
		if (generation !== token) return;
		if (live) onEngine(topic, kind, json);
		else startup.push([topic, kind, json]);
	});
	try {
		if (handedOver || generation !== token) throw new Error('Chat was updated. Reload to continue.');
		if (fresh) await kv.set('session', store);
		if (generation !== token) throw new Error('The active account changed.');
	} catch (error) {
		client.close();
		throw error;
	}
	current = store;
	ctx.client = client;
	ctx.userId = client.userId();
	live = true;
	for (const event of startup) onEngine(...event);
	startup.length = 0;
	if (state.status !== 'ready') setState({
		status: 'ready', userId: ctx.userId, deviceId: client.deviceId(), homeserver: client.homeserver(), error: undefined
	});
}

async function wipe(storeName: string) {
	await storeHeld();
	if (handedOver) return;
	await deleteStores(storeName).catch(() => {});
	const all = await indexedDB.databases?.() ?? [];
	await Promise.all(all.filter((db) => db.name?.startsWith(storeName)).map((db) => deleteDatabase(db.name!)));
}

function detach() {
	generation++;
	resetStreams();
	for (const fn of onStop) {
		try { fn(); } catch (e) { console.warn('[session] cleanup', errorMessage(e)); }
	}
	const client = ctx.client;
	ctx.client = undefined;
	ctx.userId = undefined;
	current = undefined;
	return client;
}

async function stopClient() { detach()?.close(); }

export function boot() {
	emit('session', state);
	const engine = loadEngine();
	void engine.catch(() => {});
	return exclusive(async () => {
		try {
			await storeHeld();
			const stored = await kv.get<Stored>('session');
			if (!stored) return setState({ status: 'signedOut' });
			setState({ status: 'restoring' });
			await engine;
			try { await activate(stored, false); }
			catch (error) {
				if (errorMessage(error) !== 'Not signed in' || handedOver) throw error;
				await kv.del('session');
				await wipe(stored.storeName);
				setState({ status: 'signedOut' });
			}
		} catch (error) {
			if (!handedOver) setState({ status: 'error', error: errorMessage(error) });
		}
	});
}

async function signedIn() {
	await storeHeld();
	const previous = await kv.get<Stored>('session');
	const next: Stored = { v: 2, storeName: 'chat-' + crypto.randomUUID(), key: b64(crypto.getRandomValues(new Uint8Array(32))) };
	if (ctx.client) await stopClient();
	// The previous key remains recoverable until the new session has opened.
	await activate(next, true);
	if (previous) await wipe(previous.storeName);
}

function signOut(revoke: boolean, soft = false) {
	const token = generation;
	return exclusive(async () => {
		if (handedOver || token !== generation) return;
		const stored = current;
		// A reload must not be able to recover the key once we show sign-in.
		// Keep the live account usable if the local deletion fails.
		if (!soft) await kv.del('session');
		if (handedOver || token !== generation) return;
		const client = detach();
		state = { status: 'signedOut', sync: 'idle', syncing: false };
		if (soft) state.error = 'Your server signed you out. Sign in again.';
		emit('session', state);
		// Soft logout retains the worker store for reauthentication, but
		// releases all visible account data and actions in every tab.
		if (soft) return client?.close();
		// Keep revocation and cleanup serialized with the next account, but
		// the device is already signed out even if the server is slow.
		if (client && stored && revoke) {
			try { await client.logout(stored.storeName); }
			catch (e) { console.warn('[session] logout', errorMessage(e)); }
		} else client?.close();
		if (stored) await wipe(stored.storeName);
	});
}

// All tabs share the engine's single sign-in flow. Tie each form to the
// discovery that created it, including after the engine moves to another tab.
let loginFlow: string | undefined;
let accepting = false;
function checkFlow(flowId: string) {
	if (!flowId || flowId !== loginFlow || accepting || ctx.client) throw new Error(expiredLogin);
}

handle('discover', async (server: string): Promise<LoginDetails> => {
	await loadEngine();
	if (accepting || ctx.client) throw new Error(expiredLogin);
	const flowId = loginFlow = crypto.randomUUID();
	const result = await discover(server.trim());
	checkFlow(flowId);
	return { ...JSON.parse(result), flowId };
});
handle('startOAuth', async ({ flowId, redirectUri, clientUri, clientName, logoUri }) => {
	checkFlow(flowId);
	const url = await startOAuth(redirectUri, clientUri, clientName, logoUri);
	checkFlow(flowId);
	return { url };
});
handle('abortOAuth', (flowId: string) => {
	if (flowId && flowId === loginFlow && !accepting) {
		loginFlow = undefined;
		abortOAuth();
	}
});

function completeLogin(flowId: string, authenticate: () => Promise<void>) {
	return exclusive(async () => {
		checkFlow(flowId);
		accepting = true;
		try {
			await authenticate();
			loginFlow = undefined;
			await signedIn();
		} finally {
			accepting = false;
		}
	});
}
handle('finishOAuth', ({ flowId, callbackUrl }) => completeLogin(flowId, () => finishOAuth(callbackUrl)));
handle('loginPassword', ({ flowId, username, password, deviceName }) =>
	completeLogin(flowId, () => loginPassword(username, password, deviceName)));
handle('logout', () => signOut(true));

self.addEventListener('online', () => ctx.client?.wake());

handle('accountUrl', () => call('accountUrl'));
handle('setDisplayName', (name: string) => call('setDisplayName', name));
handle('setAvatar', async (a: { data: ArrayBuffer; mimetype: string }) => {
	const client = requireClient();
	const url = await client.uploadMedia(new Uint8Array(a.data), a.mimetype);
	if (client !== ctx.client) throw new Error('The active account changed');
	await call('setAvatarUrl', { url });
});

// Wait for this device's first account snapshot before announcing presence.
// A change on another device also takes effect without another click here.
let sharePresence: boolean | undefined;
route('settings', (_, _kind, settings: SyncedSettings) => {
	emit('settings', settings);
	if (sharePresence === settings.privacy.presence) return;
	sharePresence = settings.privacy.presence;
	void applyPresence();
});

// Your own presence. Any tab you're using says so (at most every half minute); you're online
// while one has been used in the last five minutes, and away after. Turned off in Privacy: offline.
const AWAY_AFTER = 5 * 60_000;
let lastActive = 0;
let sentPresence: string | undefined;
let presenceWriting = false;
/**
 * Not before then: a failed update (servers allow one every ten seconds, and your other devices
 * send theirs too) waits that out, rather than going again with every click and being refused.
 */
let presenceRetryAt = 0;
let presenceTimer: ReturnType<typeof setTimeout> | undefined;
function schedulePresence(ms: number) {
	clearTimeout(presenceTimer);
	presenceTimer = setTimeout(() => void applyPresence(), Math.max(1, ms));
}
async function applyPresence() {
	if (!ctx.client || sharePresence === undefined || presenceWriting) return;
	// A background tab opening the account isn't an activity signal.
	if (sharePresence && !lastActive && !sentPresence) return;
	if (Date.now() < presenceRetryAt) return schedulePresence(presenceRetryAt - Date.now());
	const token = generation;
	const want = !sharePresence ? 'offline' : Date.now() - lastActive < AWAY_AFTER ? 'online' : 'unavailable';
	clearTimeout(presenceTimer);
	if (want === 'online') schedulePresence(lastActive + AWAY_AFTER - Date.now());
	if (want === sentPresence) return;
	presenceWriting = true;
	try {
		await call('setPresence', want);
		if (token === generation) sentPresence = want;
	} catch {
		if (token !== generation) return;
		sentPresence = undefined;
		presenceRetryAt = Date.now() + 10_000;
	} finally {
		if (token === generation) {
			presenceWriting = false;
			// Activity and privacy may have changed during the write.
			void applyPresence();
		}
	}
}
whenStopped(() => {
	setSnapshot('settings', undefined);
	sharePresence = undefined;
	presenceWriting = false;
	clearTimeout(presenceTimer);
	sentPresence = undefined;
	presenceRetryAt = 0;
	lastActive = 0;
});
handle('presenceActive', async () => {
	lastActive = Date.now();
	await applyPresence();
});
handle('getAccountData', (type: string) => call('getAccountData', type));
handle('setAccountData', (a: { type: string; content: unknown }) => call('setAccountData', a));
