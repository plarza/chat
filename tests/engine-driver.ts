// The engine as the iPhone runs it (native, through sdk/src/ffi.rs, the interface Swift calls),
// in a process of its own: sdk/examples/driver.rs, with JSON on stdin and stdout. For tests that
// need an account on Chat's engine outside a browser. What it watches is read by the web app's
// own reader (src/lib/client/rows.ts), so the rows are tested on the way.
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import type { Api, ApiArg, PaginationState, RoomsEvent, Space, TItem, TimelineState } from '#lib/protocol.ts';
import { isList, item, readList, room, space, timelineState } from '#lib/client/rows.ts';
import { apply, decode } from '#store/rows';

const sdk = new URL('../sdk/', import.meta.url).pathname;
export const target = `${(await Bun.$`rustc -vV`.text()).match(/host: (\S+)/)![1]}`;
const dirs: string[] = [];
const built = () => `${process.env.CARGO_TARGET_DIR ?? `${sdk}target`}/${target}/debug/examples/driver`;

/** Builds the driver (quick when nothing changed). */
export async function buildDriver() {
	// Another build, to compare with (`CHAT_DRIVER`): nothing to build.
	if (process.env.CHAT_DRIVER) return;
	const build = Bun.spawn(['cargo', 'build', '--target', target, '--example', 'driver'], { cwd: sdk, stdout: 'inherit', stderr: 'inherit' });
	if ((await build.exited) !== 0) throw new Error('the driver did not build');
}

const OLD = `${sdk}.old/sdk/`;
/** Builds the driver of the app before this one, from sdk/.old (`tests/remote.sh` unpacks it). */
export async function buildOldDriver() {
	if (process.env.CHAT_OLD_DRIVER) return;
	const build = Bun.spawn(['cargo', 'build', '--target', target, '--example', 'driver'], { cwd: OLD, stdout: 'inherit', stderr: 'inherit', env: { ...process.env, CARGO_TARGET_DIR: `${process.env.CARGO_TARGET_DIR ?? `${sdk}target`}/old` } });
	if ((await build.exited) !== 0) throw new Error('the old driver did not build');
}

/** Deletes the stores the engines made. */
export function removeStores() {
	for (const d of dirs.splice(0)) rmSync(d, { recursive: true, force: true });
}

/** Intercept a request or hold its real response while other requests keep going. */
export function proxyLink(hs: string, ms: number, intercept?: (url: URL, forward: () => Promise<Response>, req: Request) => Promise<Response | undefined>) {
	const server = Bun.serve({
		port: 0,
		idleTimeout: 0,
		async fetch(req) {
			const url = new URL(req.url);
			const forward = async () => {
				if (ms) await Bun.sleep(ms);
				const headers = new Headers(req.headers);
				headers.delete('host');
				const res = await fetch(`${hs}${url.pathname}${url.search}`, { method: req.method, headers, body: req.body ? await req.arrayBuffer() : undefined, decompress: false });
				const body = await res.arrayBuffer();
				if (ms) await Bun.sleep(ms);
				return new Response(body, { status: res.status, headers: res.headers });
			};
			return (await intercept?.(url, forward, req)) ?? forward();
		}
	});
	return { url: `http://localhost:${server.port}`, stop: () => server.stop(true) };
}

/** The chat list, in order. */
export type RoomList = Pick<RoomsEvent, 'rooms' | 'loaded'>;

/** Something watched, as it stands after an update: a list whole. */
export interface Ev {
	ev: string;
	data: unknown;
}

const bytes = (hex: string) => Uint8Array.fromHex(hex);

/** How an app from before chats came in pages says where a timeline is: all it shows is live. */
const before = (r: Parameters<typeof timelineState>[0]) => timelineState({ number: (i: number) => (i < 2 ? r.number(i) : 0), text: (i: number) => r.text(i), isNull: (i: number) => r.isNull(i) } as typeof r);

/** Reads a topic's updates: what it shows after each. */
function reader(topic: string): (update: Uint8Array) => Ev[] {
	const name = topic.split(':')[0];
	if (name === 'timeline') {
		const items: TItem[] = [];
		let about: { pagination: PaginationState; fullyRead: string | null } = { pagination: 'idle', fullyRead: null };
		return (update) => {
			for (const c of decode(update).changes) c.view ? (about = c.rows.columns < 4 ? before(c.rows.row(0)) : timelineState(c.rows.row(0))) : apply(items, c, item);
			return [{ ev: topic, data: { items: items.slice(), ...about } satisfies TimelineState }];
		};
	}
	if (name === 'rooms') {
		const list: ReturnType<typeof room>[] = [];
		let loaded = false;
		return (update) => {
			for (const c of decode(update).changes) c.view ? (loaded = c.rows.row(0).number(0) === 1) : apply(list, c, room);
			return [{ ev: topic, data: { rooms: list.slice(), loaded } satisfies RoomList }];
		};
	}
	if (name === 'spaces') {
		const list: Space[] = [];
		return (update) => {
			for (const c of decode(update).changes) apply(list, c, space);
			return [{ ev: topic, data: list.slice() }];
		};
	}
	if (name === 'events') return (update) => Array.from(decode(update).changes[0].rows, (r) => ({ ev: r.text(0), data: JSON.parse(r.text(1)) }));
	return (update) => [{ ev: topic, data: JSON.parse(decode(update).changes[0].rows.row(0).text(0)) }];
}

/** One engine, in a process of its own: this one, or another build of the driver (`bin`), on a store of its own or one an earlier engine left (`dir` and `key`). */
export class Engine {
	private p: Bun.Subprocess<'pipe', 'pipe', 'inherit'>;
	private next = 1;
	private waiting = new Map<number, { ok: (v: any) => void; fail: (e: Error) => void }>();
	readonly events: Ev[] = [];
	/** Topics that couldn't be opened. */
	readonly failures: { ev: string; error: { message: string } }[] = [];
	private watchers = new Set<() => void>();
	private readers = new Map<string, (update: Uint8Array) => Ev[]>();
	private ended?: Error;
	readonly dir: string;
	readonly key: string;
	readonly pid: number;
	constructor(opts: { bin?: string; dir?: string; key?: string } = {}) {
		this.p = Bun.spawn([opts.bin ?? process.env.CHAT_DRIVER ?? built()], { stdin: 'pipe', stdout: 'pipe', stderr: 'inherit' });
		const { pid, stdout } = this.p;
		this.pid = pid;
		this.dir = opts.dir ?? mkdtempSync(join(tmpdir(), 'chat-engine-'));
		this.key = opts.key ?? crypto.getRandomValues(new Uint8Array(32)).toHex();
		dirs.push(this.dir);
		(async () => {
			let rest = '';
			for await (const chunk of stdout.pipeThrough(new TextDecoderStream())) {
				rest += chunk;
				let nl: number;
				while ((nl = rest.indexOf('\n')) >= 0) {
					const line = rest.slice(0, nl);
					rest = rest.slice(nl + 1);
					const m = JSON.parse(line);
					if ('res' in m) {
						const w = this.waiting.get(m.res);
						this.waiting.delete(m.res);
						m.ok ? w?.ok(m.value) : w?.fail(new Error(m.error.message));
					} else {
						this.heard(m);
						for (const w of this.watchers) w();
					}
				}
			}
		})().then(() => this.end(new Error('Engine driver exited')), (error) => this.end(error));
	}

	protected heard(m: any) {
		if (m.error) this.failures.push(m);
		else this.events.push(...(this.readers.get(m.ev)?.(bytes(m.rows)) ?? []));
	}

	private end(error: Error) {
		this.ended = error;
		for (const request of this.waiting.values()) request.fail(error);
		this.waiting.clear();
		for (const watcher of this.watchers) watcher();
	}

	run(fn: string, ...args: unknown[]): Promise<any> {
		if (this.ended) return Promise.reject(this.ended);
		const id = this.next++;
		this.p.stdin.write(`${JSON.stringify({ id, fn, args })}\n`);
		this.p.stdin.flush();
		return new Promise((ok, fail) => this.waiting.set(id, { ok, fail }));
	}

	async call(method: string, arg?: unknown): Promise<any> {
		if (isList(method)) return readList(method, bytes(await this.run('list', method, arg ?? null)));
		return this.run('call', method, arg ?? null);
	}

	/** Messages with these words: a page of them, once history that could come in between is here. */
	async search(query: ApiArg<'searchPage'>) {
		for (let advance = false; ; advance = true) {
			const page = await this.call('searchPage', { ...query, advance }) as ReturnType<Api['searchPage']>;
			if (!page.pending || page.hits.length > (query.showing ?? 0)) return page.hits;
		}
	}

	/** Watches a topic from here on. A timeline is open once this answers, or can't be. */
	async subscribe(topic: string) {
		const [from, failed] = [this.events.length, this.failures.length];
		const mine = reader(topic);
		this.readers.set(topic, mine);
		await this.run('watch', topic);
		if (!topic.startsWith('timeline:')) return;
		await this.when(() => {
			const failure = this.failures.slice(failed).find((f) => f.ev === topic);
			if (failure) throw new Error(failure.error.message);
			return this.readers.get(topic) !== mine || this.events.slice(Math.min(from, this.events.length)).some((e) => e.ev === topic) || undefined;
		}, `${topic} open`);
	}

	async unsubscribe(topic: string) {
		this.readers.delete(topic);
		await this.run('unwatch', topic);
		for (const w of this.watchers) w();
	}

	/** Waits until `check`, run after each event, answers something; answers that. */
	when<T>(check: () => T | undefined, what: string, ms = 60_000): Promise<T> {
		return new Promise((ok, fail) => {
			const finish = () => {
				clearTimeout(timer);
				this.watchers.delete(watch);
			};
			const watch = () => {
				try {
					const value = check();
					if (value === undefined) {
						if (this.ended) throw this.ended;
						return;
					}
					finish();
					ok(value);
				} catch (error) {
					finish();
					fail(error);
				}
			};
			const timer = setTimeout(() => {
				finish();
				fail(new Error(`not ${what} in ${ms} ms`));
			}, ms);
			this.watchers.add(watch);
			watch();
		});
	}

	/** How a timeline stands after the latest update. */
	timeline(topic: string): TimelineState {
		const last = this.events.findLast((x) => x.ev === topic);
		if (!last) throw new Error(`no timeline on ${topic}`);
		return last.data as TimelineState;
	}

	/** All of a chat, first to last: its pages, then what's live of it. It must be open (`timeline:`), and all here. */
	async chat(roomId: string): Promise<TItem[]> {
		const topic = `timeline:${roomId}`;
		await this.when(() => this.timeline(topic).whole || undefined, `all of ${roomId}`, 240_000);
		const { live = 0, items } = this.timeline(topic);
		const table: PageInfo[] = live ? await this.call('pageTable', { roomId, below: live }) : [];
		const pages: PageContent[] = table.length ? await this.call('pages', { roomId, at: table.map((p) => p.id) }) : [];
		return [...pages.flatMap((p) => p.items), ...items];
	}

	/** Waits until an event on `topic` (or a topic starting `topic:`) carries `text`. */
	until(topic: string, text: string, ms = 60_000): Promise<Ev> {
		let index = 0;
		return this.when(() => {
			for (; index < this.events.length; index++) {
				const event = this.events[index];
				if ((event.ev === topic || event.ev.startsWith(`${topic}:`)) && JSON.stringify(event.data).includes(text)) return event;
			}
		}, `${topic} with ${text}`, ms);
	}

	async signIn(hs: string, user: string, password: string) {
		await this.run('discover', hs);
		await this.run('loginPassword', user, password, 'Chat engine test');
		return this.open();
	}

	/** Opens the account in its folder and watches what an app always does. */
	async open(sync = true) {
		const who = await this.run('open', this.dir, this.key, sync);
		for (const topic of ['session', 'crypto', 'settings', 'verification', 'history', 'rooms', 'spaces', 'events']) await this.subscribe(topic);
		return who;
	}

	stop() {
		this.p.kill();
	}

	/** As a crash or the system would. */
	kill() {
		this.p.kill('SIGKILL');
	}

	get exited() {
		return this.p.exited;
	}
}

/** The app before this one is version 2, unless a commit since is asked for (`CHAT_OLD`). */
export const VERSION_2 = !process.env.CHAT_OLD;
const oldDriver = () => process.env.CHAT_OLD_DRIVER ?? `${process.env.CARGO_TARGET_DIR ?? `${sdk}target`}/old/${target}/debug/examples/driver`;

/** Version 2's engine: it speaks in JSON, and says everything on its own. */
class Version2 extends Engine {
	constructor() {
		super({ bin: oldDriver() });
	}
	override async subscribe(topic: string) {
		await this.run('subscribe', topic);
	}
	protected override heard(m: { ev: string; data: unknown }) {
		this.events.push(m);
	}
	override call(method: string, arg?: unknown) {
		return this.run('call', method, arg ?? null);
	}
	override open() {
		return this.run('open', this.dir, this.key, true);
	}
}

/** The engine of the app before this one. */
export const oldEngine = (): Engine => (VERSION_2 ? new Version2() : new Engine({ bin: oldDriver() }));
