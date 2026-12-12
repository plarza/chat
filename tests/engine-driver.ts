// The engine as the iPhone runs it (native, through sdk/src/ffi.rs, the interface Swift calls),
// in a process of its own: sdk/examples/driver.rs, with JSON on stdin and stdout. For tests that
// need an account on Chat's engine outside a browser.
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

const sdk = new URL('../sdk/', import.meta.url).pathname;
export const target = `${(await Bun.$`rustc -vV`.text()).match(/host: (\S+)/)![1]}`;
const dirs: string[] = [];

/** Builds the driver (quick when nothing changed). */
export async function buildDriver() {
	// Another build, to compare with (`CHAT_DRIVER`): nothing to build.
	if (process.env.CHAT_DRIVER) return;
	const build = Bun.spawn(['cargo', 'build', '--target', target, '--example', 'driver'], { cwd: sdk, stdout: 'inherit', stderr: 'inherit' });
	if ((await build.exited) !== 0) throw new Error('the driver did not build');
}

/** Deletes the stores the engines made. */
export function removeStores() {
	for (const d of dirs.splice(0)) rmSync(d, { recursive: true, force: true });
}

/** Intercept a request or hold its real response while other requests keep going. */
export function proxyLink(hs: string, ms: number, intercept?: (url: URL, forward: () => Promise<Response>) => Promise<Response | undefined>) {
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
			return (await intercept?.(url, forward)) ?? forward();
		}
	});
	return { url: `http://localhost:${server.port}`, stop: () => server.stop(true) };
}

export interface Ev {
	ev: string;
	kind: string;
	data: unknown;
}

/** One engine, in a process of its own: this one, or another build of the driver (`bin`), on a store of its own or one an earlier engine left (`dir` and `key`). */
export class Engine {
	private p: Bun.Subprocess<'pipe', 'pipe', 'inherit'>;
	private next = 1;
	private waiting = new Map<number, { ok: (v: any) => void; fail: (e: Error) => void }>();
	readonly events: Ev[] = [];
	private watchers: (() => void)[] = [];
	readonly dir: string;
	readonly key: string;
	readonly pid: number;
	constructor(opts: { bin?: string; dir?: string; key?: string } = {}) {
		this.p = Bun.spawn([opts.bin ?? process.env.CHAT_DRIVER ?? `${sdk}target/${target}/debug/examples/driver`], { stdin: 'pipe', stdout: 'pipe', stderr: 'inherit' });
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
						this.events.push(m);
						for (const w of this.watchers) w();
					}
				}
			}
		})();
	}

	run(fn: string, ...args: unknown[]): Promise<any> {
		const id = this.next++;
		this.p.stdin.write(`${JSON.stringify({ id, fn, args })}\n`);
		this.p.stdin.flush();
		return new Promise((ok, fail) => this.waiting.set(id, { ok, fail }));
	}

	call(method: string, arg?: unknown) {
		return this.run('call', method, arg ?? null);
	}

	/** Waits until `check`, run after each event, answers something; answers that. */
	when<T>(check: () => T | undefined, what: string, ms = 60_000): Promise<T> {
		return new Promise((ok, fail) => {
			const found = check();
			if (found !== undefined) return ok(found);
			const timer = setTimeout(() => fail(new Error(`not ${what} in ${ms} ms`)), ms);
			const w = () => {
				const f = check();
				if (f === undefined) return;
				clearTimeout(timer);
				this.watchers.splice(this.watchers.indexOf(w), 1);
				ok(f);
			};
			this.watchers.push(w);
		});
	}

	/** Waits until an event on `topic` (or a topic starting `topic:`) carries `text`. */
	until(topic: string, text: string, ms = 60_000): Promise<Ev> {
		const hit = () => this.events.find((e) => (e.ev === topic || e.ev.startsWith(`${topic}:`)) && JSON.stringify(e.data).includes(text));
		return new Promise((ok, fail) => {
			const found = hit();
			if (found) return ok(found);
			const timer = setTimeout(() => fail(new Error(`no ${topic} with ${text} in ${ms} ms`)), ms);
			const w = () => {
				const f = hit();
				if (!f) return;
				clearTimeout(timer);
				this.watchers.splice(this.watchers.indexOf(w), 1);
				ok(f);
			};
			this.watchers.push(w);
		});
	}

	async signIn(hs: string, user: string, password: string) {
		await this.run('discover', hs);
		await this.run('loginPassword', user, password, 'Chat engine test');
		return this.run('open', this.dir, this.key, true);
	}

	stop() {
		this.p.kill();
	}
}

