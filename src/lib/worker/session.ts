// The signed-in client: sign-in (OAuth 2.0 with dynamic client registration, password as a
// fallback), restoring the session, syncing (simplified sliding sync only) and signing out.

import type { LoginDetails, SessionState } from '#lib/protocol.ts';
import { broadcast, emit, errorMessage, handle } from './hub';
import { deleteDatabase, kv } from './kv';
import {
	BackupDownloadStrategy,
	ClientBuilder,
	IndexedDbStoreBuilder,
	loadSdk,
	PresenceState,
	RoomListServiceSyncIndicator,
	SlidingSyncVersion,
	SlidingSyncVersionBuilder,
	SyncServiceState,
	type ClientInterface,
	type OAuthAuthorizationDataInterface,
	type RoomListServiceInterface,
	type Session,
	type SyncServiceInterface,
	type TaskHandleInterface
} from './sdk';

interface Stored {
	session: Session;
	storeName: string;
	passphrase: string;
}

export const ctx: {
	client?: ClientInterface;
	sync?: SyncServiceInterface;
	roomList?: RoomListServiceInterface;
	userId?: string;
} = {};

let state: SessionState = { status: 'booting', sync: 'idle', syncing: false };
const onReady: ((client: ClientInterface) => void | Promise<void>)[] = [];
const onStop: (() => void)[] = [];
const handles: TaskHandleInterface[] = [];

/** Run when a client is signed in and syncing (after restore or sign-in). */
export function whenReady(fn: (client: ClientInterface) => void | Promise<void>) {
	onReady.push(fn);
}
/** Run when the client stops (sign-out). */
export function whenStopped(fn: () => void) {
	onStop.push(fn);
}

function setState(patch: Partial<SessionState>) {
	state = { ...state, ...patch };
	emit('session', state);
}

export function requireClient(): ClientInterface {
	if (!ctx.client) throw new Error('Not signed in');
	return ctx.client;
}

// The SDK reads and writes the session through this delegate (e.g. after refreshing an
// OAuth token). It's synchronous, so the current session lives in memory and is persisted
// asynchronously.
let current: Stored | undefined;
/** The signed-in session's store: its name and passphrase, for the worker's other stores. */
export const currentStore = () => (current ? { storeName: current.storeName, passphrase: current.passphrase } : undefined);
const sessionDelegate = {
	retrieveSessionFromKeychain(userId: string): Session {
		if (current?.session.userId !== userId) throw new Error(`No session for ${userId}`);
		return current.session;
	},
	saveSessionInKeychain(session: Session) {
		if (!current) return;
		current = { ...current, session };
		void kv.set('session', current);
	}
};

function randomSecret(): string {
	const bytes = crypto.getRandomValues(new Uint8Array(32));
	return btoa(String.fromCharCode(...bytes));
}

function builder(storeName: string, passphrase: string) {
	return new ClientBuilder()
		.indexeddbStore(new IndexedDbStoreBuilder(storeName).passphrase(passphrase))
		.setSessionDelegate(sessionDelegate)
		.autoEnableCrossSigning(true)
		.backupDownloadStrategy(BackupDownloadStrategy.AfterDecryptionFailure)
		.autoEnableBackups(true)
		.threadsEnabled(true, false);
}

// ---------------------------------------------------------------------------------------------
// Boot: restore a saved session, if any.
// ---------------------------------------------------------------------------------------------

/**
 * One client per store, whatever its version. A SharedWorker is shared per script URL, so after a
 * deploy an old tab's worker and a new tab's would both open the store, which corrupts it: the
 * newer one waits, and the older one stops its client, lets go and has its tabs reload onto the
 * newer one. It lets go at once rather than when its tabs have gone: one that's frozen in the
 * background, or under someone's eyes (it reloads once it's hidden), would keep the new tab waiting
 * on its remembered chats for as long as it stayed.
 */
let handedOver = false;
function holdStore(): Promise<void> {
	const channel = new BroadcastChannel('matrix-store');
	channel.postMessage(self.location.href);
	return new Promise((held) =>
		navigator.locks.request(
			'matrix-store',
			() =>
				new Promise<void>((letGo) => {
					channel.onmessage = (e) => {
						if (e.data === self.location.href || handedOver) return;
						handedOver = true;
						channel.close();
						broadcast({ t: 'reload' });
						void stopClient().finally(() => {
							setState({ status: 'error', sync: 'idle', syncing: false, error: 'Chat was updated in another tab. Reload this one to carry on.' });
							letGo();
						});
					};
					held();
				})
		)
	);
}

export async function boot() {
	emit('session', state);
	await holdStore();
	// The SDK is most of what a first visit downloads. Someone signed out can read the sign-in
	// screen while it arrives (signing in waits for it), so only a stored session waits here.
	const sdk = loadSdk();
	sdk.catch(() => {});
	const stored = await kv.get<Stored>('session');
	if (!stored) return setState({ status: 'signedOut' });

	setState({ status: 'restoring', userId: stored.session.userId, homeserver: stored.session.homeserverUrl });
	// Apart from the restore: an SDK that didn't load says nothing about the stored session.
	try {
		await sdk;
	} catch (e) {
		return setState({ status: 'error', error: errorMessage(e) });
	}
	try {
		current = stored;
		const client = await builder(stored.storeName, stored.passphrase)
			.homeserverUrl(stored.session.homeserverUrl)
			.build();
		await client.restoreSession(stored.session);
		await start(client);
	} catch (e) {
		// The store holds the only copy of this device's keys: it stays, and the next start tries
		// again. Signing in afresh replaces it (signedIn).
		console.error('[session] restore failed', e);
		current = undefined;
		setState({ status: 'error', error: errorMessage(e) });
	}
}

// ---------------------------------------------------------------------------------------------
// Sign-in
// ---------------------------------------------------------------------------------------------

let pending: { client: ClientInterface; storeName: string; passphrase: string; oauth?: OAuthAuthorizationDataInterface } | undefined;

handle('discover', async (server: string): Promise<LoginDetails> => {
	await loadSdk();
	if (pending) await discardPending();
	const storeName = `chat-${crypto.randomUUID()}`;
	const passphrase = randomSecret();
	let client: ClientInterface;
	try {
		client = await builder(storeName, passphrase)
			.serverNameOrHomeserverUrl(server.trim())
			.slidingSyncVersionBuilder(SlidingSyncVersionBuilder.Discover)
			.build();
	} catch (e) {
		await wipe(storeName);
		const message = errorMessage(e);
		if (/sliding sync/i.test(message)) {
			return { homeserver: server, supportsOAuth: false, supportsPassword: false, slidingSync: false };
		}
		throw new Error(`No Matrix server at ${server}`);
	}
	pending = { client, storeName, passphrase };
	const details = await client.homeserverLoginDetails();
	return {
		homeserver: details.url(),
		supportsOAuth: details.supportsOauthLogin(),
		supportsPassword: details.supportsPasswordLogin(),
		slidingSync: details.slidingSyncVersion() !== SlidingSyncVersion.None
	};
});

handle('startOAuth', async (args: { redirectUri: string; clientUri: string; clientName: string; logoUri?: string }) => {
	if (!pending) throw new Error('No server');
	const oauth = await pending.client.urlForOauth(
		{
			clientName: args.clientName,
			redirectUri: args.redirectUri,
			clientUri: args.clientUri,
			logoUri: args.logoUri,
			tosUri: undefined,
			policyUri: undefined,
			staticRegistrations: new Map()
		},
		undefined,
		undefined,
		undefined,
		undefined
	);
	pending.oauth = oauth;
	return { url: oauth.loginUrl() };
});

handle('finishOAuth', async (callbackUrl: string) => {
	if (!pending) throw new Error('No sign-in in progress');
	await pending.client.loginWithOauthCallback(callbackUrl);
	await signedIn();
});

handle('abortOAuth', async () => {
	if (pending?.oauth) await pending.client.abortOauthAuth(pending.oauth);
	if (pending) pending.oauth = undefined;
});

handle('loginPassword', async (args: { username: string; password: string; deviceName: string }) => {
	if (!pending) throw new Error('Pick a server first');
	await pending.client.login(args.username, args.password, args.deviceName, undefined);
	await signedIn();
});

async function signedIn() {
	if (!pending) return;
	const { client, storeName, passphrase } = pending;
	pending = undefined;
	if (client.slidingSyncVersion() === SlidingSyncVersion.None) {
		throw new Error("This server doesn't support sliding sync");
	}
	const old = await kv.get<Stored>('session');
	current = { session: client.session(), storeName, passphrase };
	await kv.set('session', current);
	if (old) await wipe(old.storeName);
	await start(client);
}

async function discardPending() {
	const p = pending;
	pending = undefined;
	if (!p) return;
	await wipe(p.storeName);
}

// ---------------------------------------------------------------------------------------------
// Running
// ---------------------------------------------------------------------------------------------

/**
 * A send that fails on a blip (a dropped connection, a slow or restarting server) turns off that
 * room's send queue, and the SDK leaves it off: everything sent there afterwards sits pending for
 * ever. Turn it back on after a short wait, longer each time it fails again soon after, and send
 * whatever was waiting.
 */
function keepSending(client: ClientInterface) {
	const failures = new Map<string, { count: number; at: number; timer?: ReturnType<typeof setTimeout> }>();
	handles.push(
		client.subscribeToSendQueueStatus({
			onError(roomId: string, error: unknown) {
				console.warn('[send] the queue stopped in', roomId, error);
				const now = Date.now();
				const f = failures.get(roomId);
				const count = f && now - f.at < 5 * 60_000 ? f.count + 1 : 1;
				if (f?.timer) clearTimeout(f.timer);
				const wait = Math.min(60_000, 1000 * 2 ** (count - 1));
				const timer = setTimeout(() => {
					try {
						client.getRoom(roomId)?.enableSendQueue(true);
					} catch (e) {
						console.warn('[send] couldn’t restart the queue in', roomId, e);
					}
				}, wait);
				failures.set(roomId, { count, at: now, timer });
			}
		})
	);
}
self.addEventListener('online', () => {
	ctx.client?.enableAllSendQueues(true);
	resync();
});

// Asleep, a long-poll's connection dies without a word: start sync over at once on waking rather
// than wait out its timeout. A timer that fires far later than asked is how a worker sees the sleep.
let tick = Date.now();
setInterval(() => {
	const now = Date.now();
	if (now - tick > 60_000) resync();
	tick = now;
}, 10_000);
async function resync() {
	const sync = ctx.sync;
	if (!sync || state.status !== 'ready') return;
	try {
		await sync.stop();
		if (ctx.sync === sync) await sync.start();
	} catch (e) {
		console.warn('[session] couldn’t restart sync', e);
	}
}

async function start(client: ClientInterface) {
	// Handed to a newer version while this one was restoring: it mustn't touch the store now.
	if (handedOver) return destroy(client);
	ctx.client = client;
	ctx.userId = client.userId();
	setState({
		status: 'ready',
		userId: ctx.userId,
		deviceId: client.deviceId(),
		homeserver: client.homeserver(),
		error: undefined
	});

	const delegate = client.setDelegate({
		didReceiveAuthError(isSoftLogout: boolean) {
			console.warn('[session] auth error, soft logout:', isSoftLogout);
			void signOut(false, isSoftLogout);
		},
		onBackgroundTaskErrorReport(task: string, error: unknown) {
			console.error(`[session] background task ${task} failed`, error);
		}
	});
	if (delegate) handles.push(delegate);

	client.enableSendQueueUploadProgress(true);
	client.enableAllSendQueues(true);
	keepSending(client);

	ctx.sync = await client.syncService().withOfflineMode().finish();
	ctx.roomList = ctx.sync.roomListService();

	handles.push(
		ctx.sync.state({
			onUpdate(s: SyncServiceState) {
				const map: Record<number, SessionState['sync']> = {
					[SyncServiceState.Idle]: 'idle',
					[SyncServiceState.Running]: 'running',
					[SyncServiceState.Terminated]: 'terminated',
					[SyncServiceState.Error]: 'error',
					[SyncServiceState.Offline]: 'offline'
				};
				setState({ sync: map[s] ?? 'idle' });
				// Back online: anything that was waiting goes out now.
				if (s === SyncServiceState.Running) client.enableAllSendQueues(true);
			}
		}),
		ctx.roomList.syncIndicator(800, 300, {
			onUpdate(i: RoomListServiceSyncIndicator) {
				setState({ syncing: i === RoomListServiceSyncIndicator.Show });
			}
		}),
		client.subscribeToOwnProfile({
			onUpdate(profile: { displayName?: string; avatarUrl?: string }) {
				setState({ displayName: profile.displayName, avatarUrl: profile.avatarUrl });
			}
		})
	);

	for (const fn of onReady) {
		try {
			await fn(client);
		} catch (e) {
			console.error('[session] ready hook failed', e);
		}
	}
	await ctx.sync.start();

	client
		.displayName()
		.then((displayName) => setState({ displayName }))
		.catch(() => {});
	client
		.avatarUrl()
		.then((avatarUrl) => setState({ avatarUrl }))
		.catch(() => {});
}

/** Delete every IndexedDB database the SDK made for a store. */
async function wipe(storeName: string) {
	const dbs = (await indexedDB.databases?.()) ?? [];
	await Promise.all(dbs.filter((d) => d.name?.startsWith(storeName)).map((d) => deleteDatabase(d.name!)));
}

/** Drops an SDK object now, and with it what it holds open (the store), not when it's collected. */
function destroy(o: unknown) {
	try {
		(o as { uniffiDestroy?(): void } | undefined)?.uniffiDestroy?.();
	} catch {}
}

/** Stops the client: what's watching it, its sync, and (with `free`) its hold on the store. */
async function stopClient(free = true) {
	for (const fn of onStop) {
		try {
			fn();
		} catch {}
	}
	for (const h of handles.splice(0)) h.cancel();
	try {
		await ctx.sync?.stop();
	} catch {}
	if (free) for (const o of [ctx.roomList, ctx.sync, ctx.client]) destroy(o);
	ctx.client = ctx.sync = ctx.roomList = ctx.userId = undefined;
	current = undefined;
}

/** A soft logout keeps the store and its keys: the device still exists, only the token went. */
async function signOut(callServer: boolean, soft = false) {
	const client = ctx.client;
	const stored = current;
	if (callServer && client) {
		await stopClient(false);
		try {
			await client.logout();
		} catch (e) {
			console.warn('[session] server logout failed', e);
		}
	} else await stopClient(false);
	if (soft) return setState({ status: 'error', error: 'Your server signed you out. Sign in again.' });
	await kv.del('session');
	if (stored) await wipe(stored.storeName);
	state = { status: 'signedOut', sync: 'idle', syncing: false };
	emit('session', state);
}

handle('logout', () => signOut(true));

handle('accountUrl', async () => (await requireClient().accountUrl(undefined)) ?? undefined);
handle('setDisplayName', (name: string) => requireClient().setDisplayName(name));
handle('setAvatar', async (args: { data: ArrayBuffer; mimetype: string }) => {
	await requireClient().uploadAvatar(args.mimetype, new Uint8Array(args.data) as any);
});
// Privacy choices, in account data so every device follows them (Settings → Security).
export async function privacy(): Promise<{ readReceipts?: boolean; typing?: boolean; presence?: boolean }> {
	try {
		const raw = await requireClient().accountData('network.aza.chat.privacy');
		return raw ? JSON.parse(raw) : {};
	} catch {
		return {};
	}
}

// Your own presence. Any tab you're using says so (at most every half minute); you're online
// while one has been used in the last five minutes, and away after. The SDK sends it with each
// sync too, so it stays put between the updates sent here. Turned off in Privacy: offline.
const AWAY_AFTER = 5 * 60_000;
let lastActive = 0;
let sentPresence: PresenceState | undefined;
/**
 * Not before then: a failed update (servers allow one every ten seconds, and your other devices
 * send theirs too) waits that out, rather than going again with every click and being refused.
 */
let presenceRetryAt = 0;
async function applyPresence() {
	const client = ctx.client;
	if (!client || Date.now() < presenceRetryAt) return;
	const want = (await privacy()).presence === false ? PresenceState.Offline : Date.now() - lastActive < AWAY_AFTER ? PresenceState.Online : PresenceState.Unavailable;
	if (want === sentPresence) return;
	sentPresence = want;
	await client.setPresence(want, true).catch(() => {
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

handle('getAccountData', async (type: string) => {
	const raw = await requireClient().accountData(type);
	return raw ? JSON.parse(raw) : undefined;
});
handle('setAccountData', (a: { type: string; content: unknown }) => requireClient().setAccountData(a.type, JSON.stringify(a.content)));
