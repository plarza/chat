// The engine for its worker (web/lib/worker): core.wasm, all of it C (../core, worker/), with what it asks of Chrome: its threads' turns, its files, its
// network. It is asked as the engine before it was, so that the worker knows no difference.
import { files as given, folders, host as words, wasi } from './host.js';

type Core = Record<string, any> & { memory: WebAssembly.Memory };
const { Suspending, promising } = WebAssembly as any;
const enum Ask { Discover, OAuth, OAuthDone, OAuthStop, Password, Open, Close, Logout, Call, List, Preview, Watch, Next, WatchEnd, Media, Upload, File, Wake }
const encoder = new TextEncoder(), decoder = new TextDecoder();
let core: Core;

const heap = () => new Uint8Array(core.memory.buffer);
const text = (p: number) => { const m = heap(); return decoder.decode(m.subarray(p, m.indexOf(0, p))); };
const put = (b: Uint8Array) => { const p = core.web_alloc(b.length); heap().set(b, p); return p; };
const said = (s?: string) => (s === undefined ? 0 : put(encoder.encode(s + '\0')));

// ---- turns: a thread goes on until it waits for something (system.c)
let rest = 0;                                                 // where the stack begins that is Chrome's own
const stacks: number[] = [], parked = new Map<number, (() => void)[]>();
const away = () => { core.__stack_pointer.value = rest; core.web_be(0); };
const waits = (f: (...a: any[]) => any) => new Suspending((...a: any[]) => { const p = f(...a); away(); return p; });
const later = new MessageChannel(), soon: (() => void)[] = [];
later.port1.onmessage = () => soon.shift()?.();
const next = () => new Promise<void>((r) => { soon.push(r); later.port2.postMessage(0); });
const park = (at: number, ms: number) => new Promise<void>((r) => {
	let timer: ReturnType<typeof setTimeout> | undefined;
	const done = () => { clearTimeout(timer); r(); };
	parked.get(at)?.push(done) ?? parked.set(at, [done]);
	if (ms >= 0) timer = setTimeout(() => { const all = parked.get(at), i = all?.indexOf(done) ?? -1; if (i >= 0) all!.splice(i, 1); r(); }, ms);
});
const unpark = (at: number) => { const all = parked.get(at); parked.delete(at); all?.forEach((f) => f()); };
let run: (work: number) => Promise<void>, broke: (e: unknown) => void;
/** A trap leaves its memory as it stood: whatever waits is told, and the worker starts another. */
const broken = new Promise<never>((_, no) => (broke = no));
broken.catch(() => {});
function work() {
	asked = false;
	const until = performance.now() + 8;
	for (let w: number; (w = core.web_next()); ) {
		const stack = stacks.pop() ?? core.web_stack();
		core.__stack_pointer.value = stack;
		const p = run(w);
		away();
		p.then(() => { away(); stacks.push(stack); }, broke);
		if (performance.now() >= until) return ask();
	}
}
let asked = false, timer: ReturnType<typeof setTimeout> | undefined, due = Infinity;
const ask = () => { if (!asked) { asked = true; void next().then(work); } };
function start_by(ms: number) {
	if (ms <= 1) return ask();
	const when = performance.now() + ms;
	if (when >= due) return;
	clearTimeout(timer);
	due = when;
	timer = setTimeout(() => { due = Infinity; ask(); }, ms);
}

// ---- files. A store has a folder of its own, `.engine/NAME`.
type Handle = FileSystemSyncAccessHandle;
const files: (Handle | undefined)[] = [];
async function folder(path: string[], create: boolean) {
	let at = await navigator.storage.getDirectory();
	for (const name of ['.engine', ...path]) at = await at.getDirectoryHandle(name, { create });
	return at;
}
const parts = (path: string) => { const all = path.split('/').filter(Boolean), name = all.pop()!; return [all, name] as const; };
async function opened(path: string, make: boolean) {
	const [at, name] = parts(path);
	const file = await folder(at, make).then((d) => d.getFileHandle(name, { create: make })).catch(() => undefined);
	if (!file) return -1;
	// A worker that just ended can keep its files for a moment after its lock has gone.
	for (let tries = 0; ; tries++) try {
		const handle = await file.createSyncAccessHandle(), free = files.indexOf(undefined);
		return free < 0 ? files.push(handle) - 1 : ((files[free] = handle), free);
	} catch (e) {
		if (tries === 64) return console.warn('[store]', path, String(e)), -1;
		await new Promise((r) => setTimeout(r, 32));
	}
}
const tried = (f: () => number, wrong = 0) => { try { return f(); } catch { return wrong; } };
const filing = {
	file_open: waits((path: number, make: number) => opened(text(path), !!make)),
	file_delete: waits(async (path: number) => { const [at, name] = parts(text(path)); return folder(at, false).then((d) => d.removeEntry(name)).then(() => 1, () => 0); }),
	file_close: (f: number) => { files[f]?.close(); files[f] = undefined; },
	file_read: (f: number, to: number, n: number, at: number) => tried(() => files[f]!.read(heap().subarray(to, to + n), { at }), -1),
	file_write: (f: number, from: number, n: number, at: number) => { try { return +(files[f]!.write(heap().subarray(from, from + n), { at }) === n); } catch (e) { return (e as Error).name === 'QuotaExceededError' ? 0 : -1; } },
	file_cut: (f: number, size: number) => tried(() => (files[f]!.truncate(size), 1)),
	file_size: (f: number) => tried(() => files[f]!.getSize()),
	file_sync: (f: number) => tried(() => (files[f]!.flush(), 1)),
};

// ---- what the engine before this one left, taken over the first time: its store as it is, and its keys out of IndexedDB (../core/machine_import.c). Goes when nobody has any.
const b64 = (b: Uint8Array) => { let s = ''; for (let i = 0; i < b.length; i += 8192) s += String.fromCharCode(...b.subarray(i, i + 8192)); return btoa(s).replace(/=+$/, ''); };
const asked_of = <T>(r: IDBRequest<T>) => new Promise<T>((yes, no) => { r.onsuccess = () => yes(r.result); r.onerror = () => no(r.error); });
async function left(name: string): Promise<boolean> {
	const root = await navigator.storage.getDirectory(), old = await root.getDirectoryHandle('.store').then((d) => d.getDirectoryHandle(name)).catch(() => undefined);
	if (!old) return false;
	await root.getDirectoryHandle('.engine').then((d) => d.removeEntry(name, { recursive: true })).catch(() => {});   // cut off, it begins anew
	const to = await folder([name], true);
	for (const [from, as] of [[name, 'chat'], [`${name}-media`, 'media']]) {
		const pool = await root.getDirectoryHandle('.store').then((d) => d.getDirectoryHandle(from)).then((d) => d.getDirectoryHandle('.opaque')).catch(() => undefined);
		if (!pool) continue;
		for await (const f of (pool as any).values() as AsyncIterable<FileSystemFileHandle>) {   // which of them it is stands in the first 512 bytes
			const file = await f.getFile(), head = new Uint8Array(await file.slice(0, 512).arrayBuffer()), was = decoder.decode(head.subarray(0, Math.max(head.indexOf(0), 0)));
			if (file.size <= 4096 || !/^\/store\.sqlite(-wal)?$/.test(was)) continue;
			const w = await (await to.getFileHandle(as + '.db' + was.slice(13), { create: true })).createWritable();
			await w.write(file.slice(4096)), await w.close();
		}
	}
	const all = new Set((await indexedDB.databases()).map((d) => d.name)), lines: string[] = [], db = `${name}::matrix-sdk-crypto`;
	if (!all.has(db)) return true;
	const read = async (of: string, f: (store: (name: string) => IDBObjectStore | undefined) => Promise<void>) => {
		const d = await asked_of(indexedDB.open(of));
		try { await f((n) => (d.objectStoreNames.contains(n) ? d.transaction(n).objectStore(n) : undefined)); } finally { d.close(); }
	};
	const line = (kind: string, v: any, flag = false) => {
		if (Array.isArray(v)) { const o = JSON.parse(decoder.decode(new Uint8Array(v))); v = { ciphertext: b64(new Uint8Array(o.ciphertext)), nonce: b64(new Uint8Array(o.nonce)) }; }   // as it once was
		if (v?.ciphertext) lines.push(`${kind}\t${+flag}\t${v.ciphertext}\t${v.nonce}`);
	};
	await read(`${db}-meta`, async (s) => { const c = await asked_of(s('matrix-sdk-crypto')!.get('store_cipher')); lines.push(`cipher\t0\t${b64(new Uint8Array(c))}\t`); });
	await read(db, async (s) => {
		const one = async (store: string, key: string, as: string) => { const o = s(store); if (o) line(as, await asked_of(o.get(key))); };
		await one('core', 'account', 'account'), await one('core', 'private_identity', 'identity'), await one('backup_keys', 'recovery_key_v1', 'recovery_key_v1'), await one('backup_keys', 'backup_version_v1', 'backup_version_v1');
		for (const [store, as] of [['devices', 'device'], ['identities', 'identities'], ['session', 'session'], ['withheld_sessions', 'direct_withheld_info']]) { const o = s(store); if (o) for (const v of await asked_of(o.getAll())) line(as, v); }
		const groups = s('inbound_group_sessions3');
		if (groups) for (const v of await asked_of(groups.getAll())) line('inbound_group_session', v.pickled_session, !v.needs_backup);
		const tracked = s('tracked_users');
		if (tracked) { const users = asked_of(tracked.getAllKeys()), dirty = asked_of(tracked.getAll()); const [who, is] = await Promise.all([users, dirty]); who.forEach((u, i) => lines.push(`tracked_user\t0\t${b64(encoder.encode(JSON.stringify({ user_id: u, dirty: !!is[i] })))}\t`)); }
	});
	folders.add('old'), given.set(`old/${name}`, encoder.encode(lines.join('\n') + '\n'));
	return true;
}
async function taken_over(name: string) {
	given.delete(`old/${name}`);
	const root = await navigator.storage.getDirectory(), all = await indexedDB.databases();
	for (const d of all) if (d.name?.startsWith(`${name}::`)) indexedDB.deleteDatabase(d.name);
	for (const n of [name, `${name}-media`]) await root.getDirectoryHandle('.store').then((d) => d.removeEntry(n, { recursive: true })).catch(() => {});
}

// ---- the network
interface Going { stop: AbortController; quiet: number; timer?: ReturnType<typeof setTimeout>; body?: ReadableStreamDefaultReader<Uint8Array>; whole?: Uint8Array }
const going = new Map<number, Going>();
const moved = (g: Going, ms = g.quiet) => { clearTimeout(g.timer); g.timer = setTimeout(() => g.stop.abort(), ms); };
/** With XMLHttpRequest, as only that says how much of a body has gone. */
const sends = (call: number, g: Going, method: string, url: string, headers: [string, string][], body: Uint8Array<ArrayBuffer>) => new Promise<{ status: number; headers: Iterable<[string, string]> }>((yes, no) => {
	const x = new XMLHttpRequest();
	x.open(method, url);
	x.responseType = 'arraybuffer';
	for (const [k, v] of headers) x.setRequestHeader(k, v);
	x.upload.onprogress = (e) => { moved(g); core.web_sent(call, e.loaded); };
	x.onload = () => { g.whole = new Uint8Array(x.response); yes({ status: x.status, headers: x.getAllResponseHeaders().trim().split('\r\n').filter(Boolean).map((l) => { const i = l.indexOf(':'); return [l.slice(0, i), l.slice(i + 1).trim()]; }) }); };
	x.onerror = x.onabort = no;
	g.stop.signal.addEventListener('abort', () => x.abort());
	x.send(body);
});
// The page's own address may lead to the account's server too: then Chrome asks nobody's leave (a CORS preflight) before each request. Tried with the first that
// has a token, and only gone by if whoever answers there knows it as the same person.
let through: { server: string; me: string; is?: boolean } | undefined;
async function tries(token: string) {   // a token is only ever shown to our own address
	const t = through!;
	t.is = false;
	const who = await fetch('/_matrix/client/v3/account/whoami', { headers: { authorization: token }, credentials: 'omit', redirect: 'error' }).then((r) => r.json()).catch(() => undefined);
	t.is = who?.user_id === t.me;
}
const by = (url: string, token?: string) => {
	if (!through || !url.startsWith(through.server + '/_matrix/')) return url;
	if (through.is === undefined && token) void tries(token);
	return through.is ? url.slice(through.server.length) : url;
};
const network = {
	http_ask: waits(async (call: number, method: number, url: number, headers: number, body: number, length: number, quiet: number, answer: number, keeps: number, sent: number, out: number) => {
		const g: Going = { stop: new AbortController(), quiet };
		going.set(call, g);
		const lines = text(headers).split('\n'), all: [string, string][] = [];
		for (let i = 0; i + 1 < lines.length; i += 2) if (!/^(user-agent|accept-encoding)$/i.test(lines[i])) all.push([lines[i], lines[i + 1]]);   // Chrome's own
		const bytes = body ? heap().slice(body, body + length) : undefined, how = text(method), to = by(text(url), all.find(([k]) => k.toLowerCase() === 'authorization')?.[1]);
		moved(g, answer && !sent ? Math.max(answer, 1) : quiet);
		try {
			const r = sent && bytes ? await sends(call, g, how, to, all, bytes) : await fetch(to, { method: how, headers: all, body: bytes, signal: g.stop.signal, redirect: keeps ? 'manual' : 'follow', cache: 'no-store', credentials: 'omit' });
			moved(g);
			if (r instanceof Response) g.body = r.body?.getReader();
			const has = new Map([...r.headers].map(([k, v]) => [k.toLowerCase(), v])), view = new DataView(core.memory.buffer);
			view.setInt32(out, r.status, true);
			view.setFloat64(out + 8, has.has('content-encoding') ? -1 : Number(has.get('content-length') ?? -1), true);
			const p = put(encoder.encode([...has].map(([k, v]) => `${k}\0${v}\0`).join('') + '\0'));
			new DataView(core.memory.buffer).setUint32(out + 16, p, true);
			return 1;
		} catch { return 0; }
	}),
	http_next: waits(async (call: number, piece: number) => {
		const g = going.get(call)!;
		try {
			let some = g.whole;
			g.whole = undefined;
			while (!some?.length) {
				const r = g.body ? await g.body.read() : { done: true, value: undefined };
				if (r.done) return 0;
				some = r.value;
			}
			moved(g);
			const p = put(some);
			new DataView(core.memory.buffer).setUint32(piece, p, true);
			return some.length;
		} catch { return -1; }
	}),
	http_stop: (call: number) => going.get(call)?.stop.abort(),
	http_over: (call: number) => { const g = going.get(call); if (!g) return; clearTimeout(g.timer); g.stop.abort(); going.delete(call); },
};

// ---- asking
export class EngineError extends Error {
	constructor(message: string, readonly errcode?: string, readonly status?: number, readonly body?: unknown, readonly network?: boolean, readonly cancelled?: boolean) { super(message); }
}
type Said = { bytes?: Uint8Array<ArrayBuffer>; kind?: string };
const waiting = new Map<number, { yes: (s: Said) => void; no: (e: unknown) => void }>();
let tickets = 0;
const json = (s?: string) => { try { return s ? JSON.parse(s) : undefined; } catch { return s; } };
function told(ticket: number, bytes: number, length: number, kind: number, message: number, code: number, body: number, status: number, net: number, cancelled: number) {
	const w = waiting.get(ticket), or = (p: number) => (p ? text(p) : undefined);
	waiting.delete(ticket);
	if (!w) return;
	if (message) console.warn('[engine]', text(message)), w.no(new EngineError(text(message), or(code), status > 0 ? status : undefined, json(or(body)), !!net, !!cancelled));
	else w.yes({ bytes: length >= 0 ? heap().slice(bytes, bytes + length) : undefined, kind: or(kind) });
}
function asks(what: Ask, of = 0, words: (string | undefined)[] = [], n = 0, bytes?: Uint8Array, more?: Uint8Array): Promise<Said> {
	const ticket = ++tickets, s = [0, 1, 2, 3].map((i) => said(words[i]));
	const answer = new Promise<Said>((yes, no) => waiting.set(ticket, { yes, no }));
	core.web_ask(ticket, what, of, ...s, n, bytes ? put(bytes) : 0, bytes?.length ?? 0, more ? put(more) : 0, more?.length ?? 0);
	return Promise.race([answer, broken]);
}
const tells = (what: Ask, of = 0, words: (string | undefined)[] = []) => { waiting.delete(tickets + 1); const s = [0, 1, 2, 3].map((i) => said(words[i])); core.web_ask(++tickets, what, of, ...s, 0, 0, 0, 0, 0); };
const as_text = (s: Said) => (s.bytes ? decoder.decode(s.bytes) : undefined);

// ---- what the worker imports
export default async function init({ module_or_path }: { module_or_path: string }) {
	if (core) return;
	let made: Core;
	const its = () => made, h = words({ core: its, text: (p: number) => text(p) } as any) as Record<string, unknown>;
	const imports = { wasi_snapshot_preview1: wasi(its), host: { ...h, soon: start_by, now: () => performance.now(), park: waits(park), unpark, rest: waits(next), ...filing, ...network, told } };
	const module = await WebAssembly.compileStreaming(fetch(module_or_path));
	const system = imports.wasi_snapshot_preview1 as Record<string, unknown>;
	for (const i of WebAssembly.Module.imports(module)) if (i.module === 'wasi_snapshot_preview1') system[i.name] ??= () => 52;   // it isn't here (ENOSYS), and nothing of ours asks
	core = made = (await WebAssembly.instantiate(module, imports as any)).exports as Core;
	rest = core.__stack_pointer.value;
	core._initialize();
	run = promising(core.web_run);
}
export const discover = async (server: string) => as_text(await asks(Ask.Discover, 0, [server]))!;
export const startOAuth = async (redirect: string, client: string, name: string, _logo?: string) => as_text(await asks(Ask.OAuth, 0, [redirect, client, name]))!;
export const finishOAuth = async (url: string) => void (await asks(Ask.OAuthDone, 0, [url]));
export const abortOAuth = () => tells(Ask.OAuthStop);
export const loginPassword = async (user: string, password: string, device: string) => void (await asks(Ask.Password, 0, [user, password, device]));
export async function deleteStores(name: string) {
	const root = await navigator.storage.getDirectory();
	for (const at of ['.engine', '.store']) await root.getDirectoryHandle(at).then((d) => d.removeEntry(name, { recursive: true })).catch(() => {});
}

export class Feed {
	private at: Promise<number>;
	private ended = false;
	constructor(engine: number, topic: string) { this.at = asks(Ask.Watch, engine, [topic]).then((s) => Number(as_text(s))); this.at.catch(() => {}); }
	/** The next update, once there is one. Undefined once the account is closed. */
	async next(_raw?: boolean) { const at = await this.at; return this.ended ? undefined : (await asks(Ask.Next, at)).bytes; }
	end() { if (this.ended) return; this.ended = true; void this.at.then((at) => tells(Ask.WatchEnd, at), () => {}); }
}
export class Client {
	private constructor(private at: number, private who: string[]) {}
	static async open(name: string, key: Uint8Array, origin: string) {
		const old = await left(name).catch((e) => { console.warn('[engine] what was left', String(e), (e as Error)?.stack); throw e; });
		const [at, ...who] = as_text(await asks(Ask.Open, 0, [name, [...key].map((b) => b.toString(16).padStart(2, '0')).join('')]))!.split('\n');
		if (old) await taken_over(name);
		through = who[2].replace(/\/$/, '') === origin ? undefined : { server: who[2].replace(/\/$/, ''), me: who[0] };
		return new Client(Number(at), who);
	}
	userId() { return this.who[0]; }
	deviceId() { return this.who[1]; }
	homeserver() { return this.who[2]; }
	async call(method: string, arg: string) { return as_text(await asks(Ask.Call, this.open(), [method, arg])) ?? 'null'; }
	async list(method: string, arg: string) { return (await asks(Ask.List, this.open(), [method, arg])).bytes!; }
	listRaw(method: string, arg: string) { return this.list(method, arg); }
	async preview(source: string) { return (await asks(Ask.Preview, this.open(), [source])).bytes; }
	watch(topic: string) { return new Feed(this.open(), topic); }
	async media(source: string, width?: number, height?: number, animated?: boolean, reload?: boolean) { const s = await asks(Ask.Media, this.open(), [source, animated ? '1' : '', reload ? '1' : ''], width && height ? Math.max(width, height) : 0); return [s.bytes!, s.kind] as const; }
	async uploadMedia(data: Uint8Array, kind: string) { return as_text(await asks(Ask.Upload, this.open(), [kind], 0, data))!; }
	async sendAttachment(args: string, data: Uint8Array, thumbnail?: Uint8Array) { await asks(Ask.File, this.open(), [args], 0, data, thumbnail); }
	wake() { if (this.at) tells(Ask.Wake, this.at); }
	/** Lets go of the store, when it resolves. */
	async close() { const at = this.at; this.at = 0; if (at) await asks(Ask.Close, at); }
	async logout(name: string) { const at = this.open(); this.at = 0; await asks(Ask.Logout, at, [name]); await deleteStores(name); }
	private open() { if (!this.at) throw new EngineError('The connection to the client restarted'); return this.at; }
}
export function blurhash(rgba: Uint8Array, width: number, height: number): string | undefined {
	const from = put(rgba), out = core.web_alloc(128), did = core.web_blurhash(from, width, height, out), s = did ? text(out) : undefined;
	core.web_free(from), core.web_free(out);
	return s;
}
