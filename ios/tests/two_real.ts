// The app and its notification extension at one store at the same time, two processes on the engine itself (two.c), as on a phone: one syncs, reads and sends, opens and
// closes as the app comes and goes, the other is started for every push. Either is also killed anywhere. `bun ios/tests/two_real.ts [PUSHES]`, after `core/apple.sh mac`
// and `core/make.sh built`.
//
// Then: every message is in the store and readable, both ways; what the app said it would send has gone out once; no push took longer than the extension has; and on the
// wire no ratchet was used twice: a Megolm session's index, an Olm chain's, and a one-time key's id each stand for one thing only.
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { brotliDecompressSync } from 'node:zlib';
import { join } from 'node:path';
import { Engine } from '../../tests/engine-driver';
import { homeserver } from './real';

const root = join(import.meta.dir, '../..');
process.env.CHAT_DRIVER ??= join(root, 'core/build/release/driver');
const pushes = Number(process.argv[2] ?? 128), seconds = 16;
/** HARD=1: a key for every message, and half of all is killed. */
const hard = !!process.env.HARD;
const two = process.env.TWO ?? join(root, 'ios/build/mac/engine/two');
const base = join(root, '.deps/protocol/c/base');
const made = process.env.BUILT ? { exitCode: 0 } : Bun.spawnSync([join(root, 'ios/tests/build.sh'), 'with', 'clang', '-std=gnu23', '-g', '-O1', '-Wall', '-Wextra', '-Wno-unused-parameter', '-DTEST_TWO', '-I../core/include', `-I${base}`, 'tests/two.c', `${base}/base.c`, `${base}/json.c`,
	'build/mac/libchat_engine.dylib', `-Wl,-rpath,${root}/ios/build/mac`, '-o', two], { cwd: join(root, 'ios'), stdout: 'inherit', stderr: 'inherit' });
if (made.exitCode) process.exit(1);

let seed = Number(process.env.SEED ?? 7);
const roll = (n: number) => ((seed = (seed * 1103515245 + 12345) & 0x7fffffff) >> 8) % n;
let bad = 0;
const so = (is: unknown, what: string) => (is ? true : (bad++, console.log(`  ✗ ${what}`), false));

const PASSWORD = 'made up for a test';
const { url: hs, stop } = await homeserver();
const dir = mkdtempSync(join(tmpdir(), 'chat-two-')), store = join(dir, 'store'), key = crypto.getRandomValues(new Uint8Array(32)).toHex();
const api = async (method: string, path: string, token = '', body?: unknown) => {
	const r = await fetch(`${hs}/_matrix/client/v3${path}`, { method, headers: { authorization: `Bearer ${token}` }, body: body ? JSON.stringify(body) : undefined });
	return (await r.json()) as any;
};
const register = async (user: string) => {
	const all = { username: user, password: PASSWORD, initial_device_display_name: 'by hand' };
	const { session } = await api('POST', '/register', '', all);
	return (await api('POST', '/register', '', { ...all, auth: { type: 'm.login.registration_token', token: 'real', session } })).access_token as string;
};

// ==== the wire: all that leaves the store under test goes through here ==============================

const seen = new Map<string, string>();
const once = (what: string, id: string, is: string) => {
	const was = seen.get(`${what} ${id}`);
	so(was === undefined || was === is, `${what} used twice: ${id.slice(0, 24)}`);
	seen.set(`${what} ${id}`, is);
};
const bytes = (s: string) => Buffer.from(s, 'base64');
/** Fields of a vodozemac message: a version byte, then tags with numbers (…0) or bytes (…2), each once. What follows them, a MAC and a signature, has no tags. */
function fields(b: Buffer) {
	const out = new Map<number, number | Buffer>();
	let at = 1;
	const number = () => {
		let n = 0, by = 1;
		for (;;) {
			const x = b[at++];
			n += (x & 127) * by;
			if (x < 128 || at >= b.length) return n;
			by *= 128;
		}
	};
	const last = b[1] === 0x08 ? 0x12 : 0x22;                     // Megolm's ciphertext, or Olm's
	while (at < b.length && !out.has(last)) {
		const tag = b[at++];
		if (out.has(tag)) break;
		if ((tag & 7) === 0) out.set(tag, number());
		else if ((tag & 7) === 2) {
			const n = number();
			if (at + n > b.length) break;
			out.set(tag, b.subarray(at, (at += n)));
		} else break;
	}
	return out;
}
const counted = { megolm: 0, olm: 0, keys: 0 };
function watched(path: string, body: any) {
	if (path.includes('/send/m.room.encrypted/')) {
		const index = fields(bytes(body.ciphertext)).get(0x08) as number;
		once('a Megolm index', `${body.session_id}:${index}`, body.ciphertext);
		trace(`ana sends ${path.split('/').at(-1)!.slice(-6)} with ${body.session_id.slice(0, 6)}:${index}`);
		counted.megolm++;
	}
	if (path.includes('/sendToDevice/m.room.encrypted/'))
		for (const devices of Object.values<any>(body.messages)) for (const m of Object.values<any>(devices)) for (const c of Object.values<any>(m.ciphertext ?? {})) {
			let inner = bytes(c.body);
			if (c.type === 0) inner = fields(inner).get(0x22) as Buffer;
			const f = fields(inner);
			once('an Olm index', `${(f.get(0x0a) as Buffer).toString('hex')}:${f.get(0x10)}`, c.body.length > 0 ? inner.toString('base64') : '');
			counted.olm++;
		}
	if (path.endsWith('/keys/upload')) for (const [id, k] of Object.entries<any>(body.one_time_keys ?? {})) once('a one-time key', id, k.key), counted.keys++;
}
// What happened when: only printed for a message that can't be read.
const began_at = performance.now(), log: string[] = [];
const trace = (what: string) => log.push(`${(performance.now() - began_at).toFixed(0).padStart(7)} ${what}`);
const mark = (event: any) => Bun.hash(JSON.stringify(Object.values<any>(event.ciphertext ?? event.content?.ciphertext ?? {})[0]?.body ?? '')).toString(36).slice(0, 6);
const proxy = (who: 'ana' | 'ben') => Bun.serve({
	port: 0,
	idleTimeout: 0,
	async fetch(req) {
		const url = new URL(req.url), sent = req.body ? await req.arrayBuffer() : undefined;
		let body: any;
		if (sent?.byteLength) try { body = JSON.parse(new TextDecoder().decode(sent)); if (who === 'ana') watched(url.pathname, body); } catch (e) { so(e instanceof SyntaxError, `${url.pathname}: ${e}`); }
		const headers = new Headers(req.headers);
		headers.delete('host');
		try {
			const res = await fetch(`${hs}${url.pathname}${url.search}`, { method: req.method, headers, body: sent, decompress: false, signal: req.signal });
			const answer = await res.arrayBuffer();
			try {
			if (url.pathname.includes('/sendToDevice/m.room.encrypted/')) for (const m of Object.values<any>(body.messages['@ana:test.local'] ?? {})) trace(`${who} sends key ${mark(m)}: ${res.status}`);
			if (url.pathname.endsWith('/sync') && res.status === 200) {
				const raw = new Uint8Array(answer), how = res.headers.get('content-encoding');
				const plain = how === 'zstd' ? Bun.zstdDecompressSync(raw) : how === 'br' ? brotliDecompressSync(raw) : how === 'gzip' ? Bun.gunzipSync(raw) : raw;
				const t = JSON.parse(new TextDecoder().decode(plain)).extensions?.to_device;
				if (t && who === 'ana') trace(`${body.conn_id} since ${body.extensions.to_device.since} got ${(t.events ?? []).map(mark).join(' ') || 'nothing'}, next ${t.next_batch}${req.signal.aborted ? ', and was gone' : ''}`);
			}
			} catch (e) { so(false, `${url.pathname}: ${e}`); }
			return new Response(answer, { status: res.status, headers: res.headers });
		} catch {
			return new Response(null, { status: 502 });
		}
	}
});
const link = proxy('ana'), theirs = proxy('ben');

// ==== the two =======================================================================================

class App {
	private p!: Bun.Subprocess<'pipe', 'pipe', 'inherit'>;
	private lines: string[] = [];
	private heard?: () => void;
	is = false;
	start() {
		const p = (this.p = Bun.spawn([two, 'app', store, key], { stdin: 'pipe', stdout: 'pipe', stderr: 'inherit' }));
		this.lines = [], this.is = false;
		void (async () => {
			let rest = '';
			for await (const chunk of p.stdout.pipeThrough(new TextDecoderStream())) {
				const all = (rest + chunk).split('\n');
				rest = all.pop()!;
				if (this.p === p) this.lines.push(...all), this.heard?.();
			}
			this.heard?.();
		})();
		return this;
	}
	/** What it answers; undefined: it was killed meanwhile. */
	async say(line: string) {
		const p = this.p;
		p.stdin.write(`${line}\n`);
		await p.stdin.flush();
		while (!this.lines.length && this.p === p && p.exitCode === null && p.signalCode === null) await new Promise<void>((r) => ((this.heard = r), setTimeout(r, 64)));
		const said = this.p === p ? this.lines.shift() : undefined;
		trace(`the app: ${line.slice(0, 5)}, ${said}`);
		if (said?.startsWith('ok')) this.is = line === 'open' ? true : line === 'close' ? false : this.is;
		return said;
	}
	async kill() {
		const p = this.p;
		trace('the app is killed');
		p.kill('SIGKILL');
		await p.exited;
		this.start();
	}
}

const took: number[] = [], opens: number[] = [], waits: number[] = [];
const shown = { all: 0, words: 0, without: 0, killed: 0 };
async function push(room: string, event: string, text: string, kill: number) {
	const p = Bun.spawn([two, 'push', store, key, room, event], { stdout: 'pipe', stderr: 'inherit' });
	if (kill >= 0) {
		await Bun.sleep(kill);
		if (p.exitCode === null) {
			p.kill('SIGKILL');
			await p.exited;
			trace(`a push is killed: ${text}`);
			shown.killed++;
			return;
		}
	}
	const from = Date.now();
	const said = JSON.parse((await new Response(p.stdout).text()) || '{"problem":"it fell over"}');
	if (!so(!said.problem, `a push: ${said.problem}`)) return;
	shown.all++;
	took.push(said.gone), opens.push(said.open);
	trace(`a push: ${text}, ${said.said?.decrypted ? 'read' : 'not read'} after ${Math.round(said.told)}, gone after ${Math.round(said.gone)}`);
	so(said.gone < seconds * 1000, `a push took ${said.gone} ms (${Date.now() - from})`);
	if (said.said?.decrypted) so(said.said.text === text, `a push says ${JSON.stringify(said.said.text)} for ${text}`), shown.words++;
	else shown.without++, console.log(`    without its words after ${Math.round(said.told)} ms: ${text}`);
}

try {
	const [anaToken, benToken] = [await register('ana'), await register('ben'), await register('cleo')];
	const encrypted = (every?: number) => [{ type: 'm.room.encryption', state_key: '', content: { algorithm: 'm.megolm.v1.aes-sha2', ...(every && { rotation_period_msgs: every }) } }];
	const rooms: string[] = [];
	// One where every other message has a key of its own, so that most pushes bring one; and one as people have them.
	for (const [n, every] of [['Often', hard ? 1 : 2], ['Seldom', undefined]] as const) {
		const { room_id } = await api('POST', '/createRoom', benToken, { name: n, invite: ['@ana:test.local'], initial_state: encrypted(every) });
		await api('POST', `/join/${encodeURIComponent(room_id)}`, anaToken, {});
		rooms.push(room_id);
	}
	const ben = new Engine();
	await ben.signIn(`http://localhost:${theirs.port}`, 'ben', PASSWORD);
	const app = new App().start();
	so((await app.say(`signin http://localhost:${link.port} ana ${PASSWORD}`))?.startsWith('ok'), 'ana signs in');
	so((await app.say('open'))?.startsWith('ok'), 'and opens');
	for (const r of rooms) await ben.subscribe(`timeline:${r}`);
	for (let i = 0; i < 128 && !(await app.say(`send ${rooms[0]} ana 000 is here`))?.startsWith('ok'); i++) await Bun.sleep(64);   // the chat has to have come
	await ben.until(`timeline:${rooms[0]}`, 'ana 000');

	const fromBen: [string, string][] = [], fromAna: [string, string][] = [[rooms[0], 'ana 000 is here']];
	const going: Promise<unknown>[] = [];
	const latest = async (room: string, was: string) => {
		for (let i = 0; i < 640; i++) {
			const { chunk } = await api('GET', `/rooms/${encodeURIComponent(room)}/messages?dir=b&limit=8`, benToken);
			const e = chunk.find((e: any) => e.sender === '@ben:test.local' && e.type === 'm.room.encrypted');
			if (e && e.event_id !== was) return e.event_id as string;
			await Bun.sleep(16);
		}
		throw new Error('ben’s message never got there');
	};
	const last = ['', ''];
	const began = Date.now();
	let appTurn: Promise<unknown> = Promise.resolve(), n = 0;
	const kills = { app: 0 };
	for (let i = 1; i <= pushes; i++) {
		const r = roll(3) ? 0 : 1, text = `ben ${String(i).padStart(3, '0')} said`;
		await ben.call('send', { roomId: rooms[r], body: text });
		fromBen.push([rooms[r], text]);
		last[r] = await latest(rooms[r], last[r]);
		trace(`ben said ${text}`);
		// The app goes on by itself meanwhile: comes, goes, writes, or is ended.
		await appTurn;
		const does = roll(8), wait = roll(400);
		appTurn = (async () => {
			await Bun.sleep(roll(3) ? 0 : wait);
			if (does < 3) {
				const waited = await app.say(app.is ? 'close' : 'open');
				if (app.is && waited?.startsWith('ok')) waits.push(Number(waited.slice(3)));
			} else if (does < 6 && app.is) {
				const mine = `ana ${String(++n).padStart(3, '0')} wrote`, to = rooms[roll(2)];
				if ((await app.say(`send ${to} ${mine}`))?.startsWith('ok')) fromAna.push([to, mine]);
			} else if (does === 6 || hard) {
				const half = app.is ? app.say(`send ${rooms[0]} ana ??? half`) : app.say('open');
				await Bun.sleep(roll(hard ? 128 : 300));
				await app.kill();
				kills.app++;
				await half;
			}
		})();
		going.push(push(rooms[r], last[r], text, roll(hard ? 2 : 4) ? -1 : roll(hard ? 128 : 500)));
		// iOS may have two of them at once; a third waits.
		if (going.length > 1) await going.shift();
	}
	await Promise.all([...going, appTurn]);
	if (!app.is) so((await app.say('open'))?.startsWith('ok'), 'the app opens at the end');
	// Whoever is new to ana takes one of the keys that are there.
	const cleo = new Engine();
	await cleo.signIn(hs, 'cleo', PASSWORD);
	const { room_id: late } = await api('POST', '/createRoom', benToken, { name: 'Late', invite: ['@ana:test.local', '@cleo:test.local'], initial_state: encrypted() });
	await api('POST', `/join/${encodeURIComponent(late)}`, anaToken, {});
	await cleo.call('joinRoom', { idOrAlias: late });
	await cleo.until('rooms', '"Late"');
	await cleo.subscribe(`timeline:${late}`);
	await cleo.call('send', { roomId: late, body: 'cleo is new' });
	for (const [room, text] of fromAna) await ben.until(`timeline:${room}`, text, 30_000);
	await cleo.until(`timeline:${late}`, 'cleo is new');
	await Bun.sleep(1024);
	await app.say('close');

	const ana = new Engine({ dir: store, key });
	await ana.open();
	await ana.subscribe(`timeline:${late}`);
	await ana.until(`timeline:${late}`, 'cleo is new', 30_000).catch(() => so(false, 'cleo, who is new, can’t be read'));
	for (const [who, e] of [['ana', ana], ['ben', ben]] as const) for (const [i, room] of rooms.entries()) {
		await e.subscribe(`timeline:${room}`);
		const all = (await e.chat(room)).map((m) => JSON.stringify(m));
		for (const [at, text] of [...fromBen, ...fromAna]) if (at === room) {
			const times = all.filter((m) => m.includes(text)).length;
			if (!so(times === 1, `${who} has "${text}" ${times} times`)) {
				const i = log.findIndex((l) => l.includes(text));
				console.log(log.slice(Math.max(0, i - 16), i + 24).join('\n'));
			}
		}
		so(!all.some((m) => m.includes('"type":"utd"')), `${who} can't read something in ${i ? 'Seldom' : 'Often'}`);
	}
	const middle = (a: number[]) => { a.sort((x, y) => x - y); return `${Math.round(a[a.length >> 1] ?? 0)} ms (${Math.round(a.at(-1) ?? 0)} at most)`; };
	console.log(`${pushes} pushes in ${Math.round((Date.now() - began) / 1000)} s: ${shown.words} with their words, ${shown.without} without, ${shown.killed} killed; the app killed ${kills.app} times`);
	console.log(`a push took ${middle(took)}, its opening ${middle(opens)}; the app's opening ${middle(waits)}`);
	console.log(`${fromBen.length} messages to ana, ${fromAna.length} from her; on the wire ${counted.megolm} of Megolm, ${counted.olm} of Olm, ${counted.keys} one-time keys, none twice`);
	for (const e of [ana, ben, cleo]) e.stop();
	await app.kill().catch(() => {});
	app['p'].kill('SIGKILL');
} finally {
	link.stop(true), theirs.stop(true);
	rmSync(dir, { recursive: true, force: true });
	await stop();
}
console.log(bad ? `WRONG: ${bad}` : 'two at one store: all right');
process.exit(bad ? 1 : 0);
