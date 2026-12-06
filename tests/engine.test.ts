// The engine as the iPhone runs it, end to end: native (sdk/, not wasm), through the same interface
// Swift calls (sdk/src/ffi.rs), against matrix.aza.network's homeserver (vmhs on azalab-1, by
// tests/homeserver.ts). Two accounts, each on an engine of its own, talk in an encrypted chat.
//
//   bun test tests/engine.test.ts      (needs ssh to azalab-1, and Rust)
//
// sdk/examples/driver.rs is the engine with JSON on stdin and stdout.
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { removeHomeservers, startHomeserver } from './homeserver';

const name = `chat-test-engine-${process.pid}`;
const sdk = new URL('../sdk/', import.meta.url).pathname;
const target = `${(await Bun.$`rustc -vV`.text()).match(/host: (\S+)/)![1]}`;
const dirs: string[] = [];

interface Ev {
	ev: string;
	kind: string;
	data: unknown;
}

/** One engine, in a process of its own. */
class Engine {
	private p = Bun.spawn([`${sdk}target/${target}/debug/examples/driver`], { stdin: 'pipe', stdout: 'pipe', stderr: 'inherit' });
	private next = 1;
	private waiting = new Map<number, { ok: (v: any) => void; fail: (e: Error) => void }>();
	readonly events: Ev[] = [];
	private watchers: (() => void)[] = [];
	readonly dir = mkdtempSync(join(tmpdir(), 'chat-engine-'));
	readonly key = crypto.getRandomValues(new Uint8Array(32)).toHex();

	constructor() {
		dirs.push(this.dir);
		(async () => {
			let rest = '';
			for await (const chunk of this.p.stdout.pipeThrough(new TextDecoderStream())) {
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
		return this.run('open', this.dir, this.key, null, true);
	}

	stop() {
		this.p.kill();
	}
}

let HS = '';
let roomId = '';
let readId = '';
let unreadId = '';
const engines: Engine[] = [];
const PASSWORD = 'bench-password';

beforeAll(async () => {
	const build = Bun.spawn(['cargo', 'build', '--target', target, '--example', 'driver'], { cwd: sdk, stdout: 'inherit', stderr: 'inherit' });
	HS = await startHomeserver(name, { serverName: 'test.local', registrationToken: 'bench' });
	if ((await build.exited) !== 0) throw new Error('the driver did not build');
	process.env.BENCH_HS = HS;
	process.env.BENCH_SERVER_NAME = 'test.local';
	const { account } = await import('../bench/matrix.ts');
	const [ana, ben] = [await account('ana'), await account('ben')];
	roomId = await ana.createRoom({
		name: 'Native',
		invite: [ben.userId],
		initial_state: [{ type: 'm.room.encryption', state_key: '', content: { algorithm: 'm.megolm.v1.aes-sha2' } }]
	});
	await ben.join(roomId);

	// Read to the end, and three after what was read.
	readId = await ana.createRoom({ name: 'Read', invite: [ben.userId] });
	unreadId = await ana.createRoom({ name: 'Unread', invite: [ben.userId] });
	await ben.join(readId);
	await ben.join(unreadId);
	let last = '';
	for (let i = 0; i < 40; i++) last = await ana.send(readId, { msgtype: 'm.text', body: `read ${i}` });
	await ben.receipt(readId, last);
	await ben.receipt(unreadId, await ana.send(unreadId, { msgtype: 'm.text', body: 'seen' }));
	for (let i = 0; i < 3; i++) await ana.send(unreadId, { msgtype: 'm.text', body: `new ${i}` });
}, 900_000);

afterAll(async () => {
	for (const e of engines) e.stop();
	await removeHomeservers([name]);
	for (const d of dirs) rmSync(d, { recursive: true, force: true });
});

test('signs in, syncs the chats, and an encrypted message reaches the other account', async () => {
	const ana = new Engine();
	const ben = new Engine();
	engines.push(ana, ben);
	const who = await ana.signIn(HS, 'ana', PASSWORD);
	expect(who.userId).toBe('@ana:test.local');
	await ben.signIn(HS, 'ben', PASSWORD);
	await ana.until('rooms', '"Native"');
	await ben.until('rooms', '"Native"');

	await ana.run('subscribe', `timeline:${roomId}`);
	await ben.run('subscribe', `timeline:${roomId}`);
	await ben.call('send', { roomId, body: 'Hello from the native engine' });
	const got = await ana.until(`timeline:${roomId}`, 'Hello from the native engine');
	// Decrypted, not "unable to decrypt".
	expect(JSON.stringify(got.data)).toContain('"type":"text"');
	await ben.until(`timeline:${roomId}`, '"state":"sent"');

	// Its Markdown, made HTML by the engine.
	await ben.call('send', { roomId, body: '**Bold** and https://aza.network' });
	const md = await ana.until(`timeline:${roomId}`, 'and https://aza.network');
	expect(JSON.stringify(md.data)).toContain('<strong>Bold</strong> and <a href=\\"https://aza.network\\">https://aza.network</a>');
}, 180_000);

/** A room's summary as the engine last sent it. */
function summary(e: Engine, id: string) {
	for (let i = e.events.length - 1; i >= 0; i--) {
		const ev = e.events[i];
		if (ev.ev !== 'rooms') continue;
		const r = (ev.data as { rooms: { id: string; unread: { messages: number; notifications: number } }[] }).rooms.find((r) => r.id === id);
		if (r) return r;
	}
}

test('signed in afresh, what was read stays read', async () => {
	const ben = new Engine();
	engines.push(ben);
	await ben.signIn(HS, 'ben', PASSWORD);
	await ben.until('rooms', '"Unread"');
	// Long enough for the first sync and the rooms' history to come in behind it.
	await Bun.sleep(8_000);
	expect(summary(ben, readId)?.unread.messages).toBe(0);
	expect(summary(ben, unreadId)?.unread.messages).toBe(3);
}, 60_000);

test('a file goes up encrypted, and the other account downloads and decrypts it', async () => {
	const [ana, ben] = engines;
	const bytes = new TextEncoder().encode('the native engine uploads this');
	await ana.run('sendAttachment', { roomId, localId: 'up1', filename: 'note.txt', mimetype: 'text/plain', kind: 'file' }, Buffer.from(bytes).toString('hex'));
	await ana.until('upload:up1', `"total":${bytes.length}`);
	const ev = await ben.until(`timeline:${roomId}`, '"filename":"note.txt"');
	const source = JSON.stringify(ev.data).match(/"source":"((?:[^"\\]|\\.)*)"/)?.[1];
	expect(source).toBeTruthy();
	const media = await ben.run('media', JSON.parse(`"${source}"`));
	expect(media.bytes).toBe(bytes.length);
}, 120_000);

test('reopened, the store shows the chats before the network answers', async () => {
	const ana = engines[0];
	await ana.run('close');
	ana.events.length = 0;
	const t = performance.now();
	await ana.run('open', ana.dir, ana.key, null, false);
	await ana.until('rooms', '"Native"', 5_000);
	expect(performance.now() - t).toBeLessThan(2_000);
}, 30_000);
