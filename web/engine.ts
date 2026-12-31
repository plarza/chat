// The engine for the C app in Chrome: the web app's own worker (web/lib/worker), which has the account, its keys and its store, asked by number (engine.c). Every tab shares one.
import { Link } from '#store';
import type { SessionState } from '#lib/protocol.ts';

type Core = Record<string, any> & { memory: WebAssembly.Memory };
const enum Ask { Discover, OAuth, OAuthDone, OAuthStop, Password, Wipe, Open, Close, Logout, Call, List, Media, MediaTo, Upload, File, Next, Wake, Allow }
const READS = ['pageTable', 'pages', 'findPage', 'preview'];
const NAME = `chat:${new URL('worker.js', document.baseURI).pathname}`, encoder = new TextEncoder(), decoder = new TextDecoder();

let link: Link;

// ---- who is signed in
let own = false;                                              // it is this tab that signs in or out just now
let session: SessionState = { status: 'booting', sync: 'idle', syncing: false } as SessionState;
let heard: (() => void)[] = [];
function follow() { link.live('session', (b) => {
	const was = session.status;
	session = JSON.parse(decoder.decode(b));
	if (!own && ((was === 'ready' && session.status === 'signedOut') || (was === 'signedOut' && session.status === 'ready'))) location.reload();   // in another tab: this one begins anew
	if (session.reload) {                                       // another took the store: this one takes it back once it is looked at
		const shown = () => document.visibilityState === 'visible' && location.reload();
		document.hidden ? document.addEventListener('visibilitychange', shown) : setTimeout(shown, 1024);
	}
	for (const f of heard.splice(0)) f();
}, () => {}, { hidden: true }); }
const until = async (is: () => boolean) => { while (!is()) await new Promise<void>((r) => heard.push(r)); };
/** What a call hears of the others, until `stop`. */
export const callTopic = (id: string, hear: (all: any[]) => void) => link.live(`call:${id}`, (b) => hear(JSON.parse(decoder.decode(b))), () => {}, { hidden: true });
/** What the worker says is new, for whichever tab is to show it. */
export const notices = (show: (n: any, tab: string) => void) => void link.live('notify', (b) => { for (const n of JSON.parse(decoder.decode(b))) show(n, link.tab); }, () => {}, { hidden: true });
/** Whether there is an account to open. Known a moment after the page is there. */
export async function signedIn() {
	link = new Link(NAME, () => new Worker('worker.js', { type: 'module', name: 'chat-engine' }));
	follow();
	await until(() => session.status !== 'booting');
	return session.status !== 'signedOut';
}

class Problem extends Error {
	constructor(readonly of: { message: string; code?: string; status?: number; body?: string; network?: boolean }) { super(of.message); }
}
export async function call(method: string, arg?: unknown): Promise<any> {
	const r = (await link.call('asked', { arg: { method, arg } })) as { problem?: any; value?: unknown } | undefined;
	if (r?.problem) throw new Problem(r.problem);
	return r?.value;
}

// ---- watched topics: each update waits here until C asks for it
interface Watch { updates: Uint8Array[]; ended: boolean; ask?: number; stop(): void }
const watches = new Map<number, Watch>();
let watch_n = 0;
const HIDDEN = new Set(['rooms', 'events', 'session', 'settings', 'spaces']);

export function host({ core, text }: { core: () => Core; text: (at: number) => string }) {
	const put = (b: Uint8Array) => { const p = core().web_alloc(Math.max(b.length, 1)); new Uint8Array(core().memory.buffer).set(b, p); return p; };
	const words = (s?: string | null) => (s === undefined || s === null ? 0 : put(encoder.encode(s + '\0')));
	const taken = (at: number, n: number) => new Uint8Array(core().memory.buffer).slice(at, at + n);
	const answer = (ticket: number, b?: Uint8Array | string | null, kind?: string) => {
		const bytes = typeof b === 'string' ? encoder.encode(b) : b, k = words(kind);
		core().web_answer(ticket, bytes ? put(bytes) : 0, bytes ? bytes.length : -1, k);
		core().web_free(k);
	};
	const problem = (ticket: number, e: any) => {
		const p = e instanceof Problem ? e.of : { message: String(e?.message ?? e) }, all = [words(p.message), words(p.code), words(p.body)];
		core().web_problem(ticket, ...all, p.status ?? 0, !!p.network, false);
		all.forEach((a) => a && core().web_free(a));
	};
	const next = (w: Watch) => {
		if (!w.ask || (!w.updates.length && !w.ended)) return;
		const ticket = w.ask;
		w.ask = undefined;
		answer(ticket, w.updates.shift());
	};
	const who = () => JSON.stringify({ userId: session.userId, deviceId: session.deviceId, homeserver: session.homeserver });
	let flow = '';

	const asked = async (what: Ask, one: string, two: string | undefined, three: string | undefined, number: number, bytes: Uint8Array<ArrayBuffer>, more: Uint8Array<ArrayBuffer> | undefined): Promise<[(Uint8Array | string | null)?, string?]> => {
		switch (what) {
			case Ask.Discover: {
				const found = await call('discover', one);
				flow = found.flowId;
				return [JSON.stringify(found)];
			}
			case Ask.OAuth: {
				// Back to this page and not to the phone's app. A loopback address may be gone back to, but an authorization server wants an https one for who asks.
				const here = /^https?:\/\/(localhost|127\.0\.0\.1|\[::1\])(:|$)/.test(location.origin) ? 'https://aza.network' : location.origin;
				return [(await call('startOAuth', { flowId: flow, redirectUri: `${location.origin}/oauth/callback`, clientUri: here, clientName: three })).url];
			}
			case Ask.OAuthDone: own = true; await call('finishOAuth', { flowId: flow, callbackUrl: one }); return [who()];
			case Ask.OAuthStop: await call('abortOAuth', flow); return [];
			case Ask.Password: own = true; await call('loginPassword', { flowId: flow, username: one, password: two, deviceName: three }); await until(() => session.status === 'ready'); return [who()];
			case Ask.Open:
				await until(() => session.status === 'ready' || session.status === 'signedOut' || session.status === 'error');
				own = false;
				if (session.status !== 'ready') throw new Problem({ message: session.error ?? 'Not signed in' });
				return [who()];
			case Ask.Logout: own = true; await call('logout'); return [];
			case Ask.Wipe: case Ask.Close: case Ask.Allow: return [];   // the worker has its own, one for all tabs
			case Ask.Wake: await call('wake'); return [];
			case Ask.Call: { const s = await call('raw', { method: one, json: two ?? '' }); return [s === 'null' || !s ? null : s]; }
			case Ask.List: return [await call('rawList', { method: one, json: two ?? '' })];
			case Ask.Media: {
				const { data, mimetype } = await call('media', { source: one, width: number || undefined, height: number || undefined, animated: !!two, reload: !!three });
				return [new Uint8Array(await (data as Blob).arrayBuffer()), mimetype];
			}
			case Ask.Upload: return [await call('uploadMedia', { data: new Blob([bytes]), mimetype: one })];
			case Ask.File: {
				const a = JSON.parse(one);
				await call('sendAttachment', { ...a, data: new Blob([bytes]), thumbnail: more && a.thumbnail ? { ...a.thumbnail, data: new Blob([more]) } : undefined });
				return [];
			}
			default: throw new Problem({ message: 'Not here yet' });
		}
	};
	return {
		ask: (ticket: number, what: Ask, one: number, two: number, three: number, number: number, at: number, n: number, more: number, more_n: number) => {
			if (what === Ask.Next) {
				const w = watches.get(number);
				if (!w) return queueMicrotask(() => answer(ticket));
				w.ask = ticket;
				return queueMicrotask(() => next(w));
			}
			const said = (p: number) => (p ? text(p) : undefined);
			asked(what, said(one) ?? '', said(two), said(three), number, taken(at, n), more ? taken(more, more_n) : undefined).then(([b, kind]) => ticket && answer(ticket, b, kind), (e) => ticket && problem(ticket, e));
		},
		ask_no_more: () => {},
		watch: (topic: number) => {
			const name = text(topic), n = ++watch_n, w: Watch = { updates: [], ended: false, stop: () => {} };
			const live = link.live(`raw:${name}`, (b) => { w.updates.push(b); next(w); }, () => { w.ended = true; next(w); }, { hidden: HIDDEN.has(name.split(':')[0]) });
			w.stop = () => live.stop();
			watches.set(n, w);
			return n;
		},
		watch_end: (n: number) => { const w = watches.get(n); if (!w) return; w.stop(); w.ended = true; w.updates = []; next(w); watches.delete(n); },
		blurhash: () => 0,
	};
}
/** What C waits for: from the store, in a millisecond or two. */
export const read = (core: () => Core, text: (at: number) => string) => async (what: number, json: number, length: number) => {
	const arg = text(json);
	const b: Uint8Array | null = await call('rawRead', { what: READS[what], json: arg }).catch((e) => (console.warn('[read]', READS[what], String(e)), null));
	if (!b) return 0;
	const p = core().web_alloc(Math.max(b.length, 1));
	new Uint8Array(core().memory.buffer).set(b, p);
	new DataView(core().memory.buffer).setUint32(length, b.length, true);
	return p;
};
