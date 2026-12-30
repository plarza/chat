// The signed-in account: sign-in (OAuth 2.0 with dynamic client registration, password as a
// fallback), restoring the session, and signing out. The engine (sdk/) does the rest: it syncs,
// keeps the store, and answers what changed to whoever watches.

import type { Source } from '#store/serve';
import init, { Client, deleteStores, discover, finishOAuth, abortOAuth, loginPassword, startOAuth, type Feed } from '#lib/core/core.js';
import wasm from '#lib/core/core_bg.wasm?url';
import { expiredLogin, type LoginDetails, type SessionState } from '#lib/protocol.ts';
import { decode, type Rows } from '#store/rows';
import { deleteDatabase, kv } from './kv';
import { handle, session } from './topics';

/** What the worker keeps of an account: its store, and the key that opens it. */
interface Stored {
	v: 2;
	storeName: string;
	/** The store's key, base64 (32 bytes). */
	key: string;
}

/** Each version's tabs share a worker of their own: its messages are its own version's. */
export const workerName = `chat:${self.location.pathname}${self.location.search}`;

export const ctx: { client?: Client; userId?: string } = {};

let state: SessionState = { status: 'booting', sync: 'idle', syncing: false };
const onStop: (() => void)[] = [];
/** Told of each new account's client as it opens. */
const onStart: ((client: Client) => void)[] = [];
/** Waiting for an account, or for there to be none. */
let waiting: (() => void)[] = [];

/** Run when the client stops (sign-out). */
export function whenStopped(fn: () => void) {
	onStop.push(fn);
}
export function whenStarted(fn: (client: Client) => void) {
	onStart.push(fn);
}

export const errorMessage = (e: unknown) => String((e as Error)?.message ?? e);

function setState(patch: Partial<SessionState>) {
	state = { ...state, ...patch };
	session.say({ ...state });
	const woken = waiting;
	waiting = [];
	for (const w of woken) w();
}
const changed = () => new Promise<void>((r) => waiting.push(r));

/** Waits for an account to be open; there being none is an error. */
export async function signedIn() {
	while (!ctx.client) {
		if (state.status === 'signedOut' || state.status === 'error') throw new Error('Sign in to continue');
		await changed();
	}
}

export function requireClient(): Client {
	if (!ctx.client) throw new Error('Sign in to continue');
	return ctx.client;
}

const json = (arg: unknown) => (arg === undefined ? '' : JSON.stringify(arg));

/** A request to the engine, by the protocol's name for it. */
export async function call<T = unknown>(method: string, arg?: unknown): Promise<T> {
	const out = await requireClient().call(method, json(arg));
	return out === 'null' ? (undefined as T) : (JSON.parse(out) as T);
}

/** One whose answer is a list: rows, which the tab reads. */
export const list = (method: string, arg?: unknown) => requireClient().list(method, json(arg));

/** Watches a topic of the engine's, from account to account: the first update of each says so. */
export function watch(topic: string, raw = false): Source {
	let ended = false;
	let failed = false;
	let feed: Feed | undefined;
	let from: Client | undefined;
	return {
		async next() {
			while (!ended) {
				// Closed, or not open yet: another client is.
				while (!ended && (!ctx.client || (ctx.client === from && !feed))) await changed();
				if (ended || failed) return;
				if (!feed) feed = (from = ctx.client!).watch(topic);
				// Said once. Asked again it would only fail again.
				const update = (await feed.next(raw).catch((e: unknown) => {
					failed = true;
					throw e;
				})) as Uint8Array | undefined;
				if (update) return update;
				feed = undefined;
			}
			return undefined;
		},
		change() {},
		free() {
			ended = true;
			feed?.end();
			feed = undefined;
		}
	};
}

let loading: Promise<void> | undefined;
function loadEngine(): Promise<void> {
	return (loading ??= init({ module_or_path: wasm }).then(() => {}));
}

let current: Stored | undefined;

const b64 = (b: Uint8Array) => btoa(String.fromCharCode(...b));
const unb64 = (s: string) => Uint8Array.from(atob(s), (c) => c.charCodeAt(0));

/** What the engine says of the session, and what ends it. */
async function follow(client: Client) {
	const read = async (topic: string, hear: (rows: Rows) => void) => {
		const feed = client.watch(topic);
		for (;;) {
			const update = (await feed.next()) as Uint8Array | undefined;
			if (!update || ctx.client !== client) return;
			for (const c of decode(update).changes) hear(c.rows);
		}
	};
	void read('session', (rows) => {
		const { status, error, ...rest } = JSON.parse(rows.text(0, 0)) as SessionState;
		setState({ ...rest, status: status === 'error' ? 'error' : 'ready', error: error ?? undefined });
	});
	void read('events', (rows) => {
		for (const r of rows) {
			const [name, value] = [r.text(0), JSON.parse(r.text(1))];
			if (name === 'signedOut') void signOut(false, !!value.soft);
			else for (const fn of onEvent) fn(name, value);
		}
	});
}
const onEvent: ((name: string, value: any) => void)[] = [];
/** Events of the engine's, as they come: a watched room's, to-device messages. */
export function whenHappens(fn: (name: string, value: any) => void) {
	onEvent.push(fn);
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
					setState({ reload: true });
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
					// To the C app at /new.html: this one's tabs come back to it only when they are looked at, or the two would take it from each other for ever.
					setState({ reload: true, later: String(e.data).includes('/c-') });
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

// A client counts once it's open and kept, unless another took its place meanwhile.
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
	const client = await Client.open(store.storeName, unb64(store.key), self.location.origin);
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
	setState({ status: 'ready', userId: ctx.userId, deviceId: client.deviceId(), homeserver: client.homeserver(), error: undefined });
	void follow(client);
	for (const fn of onStart) fn(client);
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

/** The page is going away: what waits is written. */
export async function settle() {
	await stopClient();
}

export function boot() {
	setState({});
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
				// Its encryption keys may still be there: they stay until another sign-in has opened.
				setState({ status: 'signedOut' });
			}
		} catch (error) {
			if (!handedOver) setState({ status: 'error', error: errorMessage(error) });
		}
	});
}

/** A sign-in just finished: its account's store, in place of the one before. */
async function openNew() {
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
		setState(soft ? { error: 'Your server signed you out. Sign in again.' } : {});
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
			await openNew();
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

/** Whether the worker still answers. */
handle('ping', () => true);
handle('setAvatar', async (a: { data: Blob; mimetype: string }) => {
	const client = requireClient();
	const url = await client.uploadMedia(new Uint8Array(await a.data.arrayBuffer()), a.mimetype);
	if (client !== ctx.client) throw new Error('The active account changed');
	await call('setAvatarUrl', { url });
});

// Your own presence is the engine's to say: any tab you're using tells it (at most every half
// minute), and it does the rest.
handle('presenceActive', () => call('setActive', true));
