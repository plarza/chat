// The engine for its worker (src/lib/worker): core.wasm, all of it C (../core, worker/), with what it asks of Chrome: its threads' turns, its files, its
// network. It is asked as the engine before it was, so that the worker knows no difference.
import { host as words, wasi } from './host.js';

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

// ---- files. A store has a folder of its own, `.chat/NAME`.
type Handle = FileSystemSyncAccessHandle;
const files: (Handle | undefined)[] = [];
async function folder(path: string[], create: boolean) {
	let at = await navigator.storage.getDirectory();
	for (const name of ['.chat', ...path]) at = await at.getDirectoryHandle(name, { create });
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
const network = {
	http_ask: waits(async (call: number, method: number, url: number, headers: number, body: number, length: number, quiet: number, answer: number, keeps: number, sent: number, out: number) => {
		const g: Going = { stop: new AbortController(), quiet };
		going.set(call, g);
		const lines = text(headers).split('\n'), all: [string, string][] = [];
		for (let i = 0; i + 1 < lines.length; i += 2) if (!/^(user-agent|accept-encoding)$/i.test(lines[i])) all.push([lines[i], lines[i + 1]]);   // Chrome's own
		const bytes = body ? heap().slice(body, body + length) : undefined, how = text(method), to = text(url);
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
	if (message) w.no(new EngineError(text(message), or(code), status > 0 ? status : undefined, json(or(body)), !!net, !!cancelled));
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
	const { instance } = await WebAssembly.instantiateStreaming(fetch(module_or_path), imports as any);
	core = made = instance.exports as Core;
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
	for (const at of ['.chat', '.store']) await root.getDirectoryHandle(at).then((d) => d.removeEntry(name, { recursive: true })).catch(() => {});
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
	static async open(name: string, _key: Uint8Array, _origin: string) {
		const [at, ...who] = as_text(await asks(Ask.Open, 0, [name]))!.split('\n');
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
