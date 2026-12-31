// Chat whole, on a real homeserver, with real encryption: what somebody does is done on the screen of one chat-real (real.sh) after the other, and what came of it is
// looked for on the others'. `tests/real.sh [STEP…]`; the steps are at the end. Prints what isn't as it should be; its pictures are in $KEEP, if that is said.
//
// The homeserver is matrix.aza.network's build of vmhs in a folder of its own on azalab-1, on loopback there and reached through ssh, with people who are only in it. At
// the end that folder goes, and the temporary one here: nothing else is touched. (tests/homeserver.ts isn't used, as it also sweeps up what other runs left.)
import { mkdirSync, mkdtempSync, rmSync, readdirSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

const root = join(import.meta.dir, '../..');
const program = process.env.CHAT_VMHS_TEST ?? 'bash /var/tmp/rebuild/chat/src/tests/vmhs-test.sh';
let folder = '', pictures = '';                                // made by main: others only want the homeserver from here
export const PASSWORD = 'made up for a test';

// ==== the homeserver ===============================================================================

const free = () => {
	const probe = Bun.listen({ hostname: '127.0.0.1', port: 0, socket: { data() {} } });
	const { port } = probe;
	probe.stop(true);
	return port;
};
const config = `server_name = "test.local"

[http]
listen = "0.0.0.0:8008"
max_upload_body_bytes = 268435456
request_timeout_secs = 900

[database]
backend = "foundationdb"
fdb_cluster_file = "fdb.cluster"

[auth]
registration = "token"
registration_tokens = ["real"]

[auth.rate_limits]
login_per_address = { burst = 100000, interval_ms = 1 }
register_per_address = { burst = 100000, interval_ms = 1 }

[media]
backend = "fs"
path = "media"

[appservice]
registration_files = ["appservice.yaml"]
`;
/** Says things as anybody here, at any time. */
const anybody = `id: seeds
url: null
as_token: seeds-as
hs_token: seeds-hs
sender_localpart: seeds
rate_limited: false
namespaces:
  users:
    - exclusive: false
      regex: "@.*:test[.]local"
`;
export async function homeserver() {
	const dir = `.cache/chat-tests/chat-real-${process.pid}`, local = free(), remote = 20000 + Math.floor(Math.random() * 40000);
	const ssh = Bun.spawn(['ssh', '-o', 'ControlPath=none', '-o', 'BatchMode=yes', '-o', 'ExitOnForwardFailure=yes', '-L', `${local}:127.0.0.1:${remote}`, 'azalab-1', `cd && mkdir -p ${dir} && VMHS_CONFIG='${config}' VMHS_APPSERVICE='${anybody}' exec ${program} ${dir} ${remote}`],
		{ stdin: 'pipe', stdout: 'ignore', stderr: 'pipe' });
	let log = '';
	void (async () => {
		const decoder = new TextDecoder();
		for await (const chunk of ssh.stderr) log = (log + decoder.decode(chunk, { stream: true })).slice(-8000);
	})();
	const url = `http://localhost:${local}`;
	const stop = async () => {
		ssh.stdin.end();
		await Promise.race([ssh.exited, Bun.sleep(16_384)]);
		ssh.kill();
		await Bun.spawn(['ssh', '-o', 'ControlPath=none', '-o', 'BatchMode=yes', 'azalab-1', `rm -rf ${dir}`]).exited;   // its own folder and nothing else
	};
	const until = Date.now() + 65_536;
	while (!(await fetch(`${url}/_matrix/client/versions`).then((r) => r.ok, () => false))) {
		if (ssh.exitCode !== null || Date.now() > until) {
			await stop();
			throw new Error(`no homeserver: ${log}`);
		}
		await Bun.sleep(256);
	}
	return { url, stop, log: () => log };
}
let hs = '';
export async function account(user: string) {
	const register = (auth: object) => fetch(`${hs}/_matrix/client/v3/register`, { method: 'POST', body: JSON.stringify({ username: user, password: PASSWORD, inhibit_login: true, auth }) });
	const { session } = (await (await register({})).json()) as { session?: string };
	const made = await register({ type: 'm.login.registration_token', token: 'real', session });
	if (!made.ok) throw new Error(`no account: ${await made.text()}`);
	return `@${user}:test.local`;
}

/** Asked of the homeserver as `who`; `at`: as if it had been then. */
async function as(who: string, method: string, path: string, body: unknown = {}, at?: number) {
	const url = new URL(`${hs}/_matrix/client/v3${path}`);
	url.searchParams.set('user_id', `@${who}:test.local`);
	if (at) url.searchParams.set('ts', String(at));
	const res = await fetch(url, { method, headers: { authorization: 'Bearer seeds-as', 'content-type': 'application/json' }, body: method === 'GET' ? undefined : JSON.stringify(body) });
	const is = (await res.json()) as Record<string, string>;
	if (!res.ok) throw new Error(`${method} ${path}: ${res.status} ${JSON.stringify(is)}`);
	return is;
}

/** The way to the homeserver, which can be slow, or gone. What `on` answers itself isn't passed on. */
export function way() {
	const port = free();
	const it = { url: `http://localhost:${port}`, ms: 0, on: undefined as undefined | ((url: URL, req: Request, body: ArrayBuffer | undefined) => Promise<Response | undefined> | Response | undefined), asked: [] as string[], ended: '' };
	let server: ReturnType<typeof Bun.serve> | undefined;
	const open = () => {
		server ??= Bun.serve({
			port,
			hostname: 'localhost',
			idleTimeout: 0,
			maxRequestBodySize: 2 ** 30,
			async fetch(req) {
				const url = new URL(req.url);
				it.asked.push(`${req.method} ${url.pathname}`);
				const sent = req.body ? await req.arrayBuffer() : undefined;
				const own = await it.on?.(url, req, sent);
				if (own) return own;
				if (it.ms) await Bun.sleep(it.ms / 2);
				const headers = new Headers(req.headers);
				headers.delete('host');
				try {
					const res = await fetch(`${hs}${url.pathname}${url.search}`, { method: req.method, headers, body: sent, decompress: false, signal: req.signal });
					const body = await res.arrayBuffer();
					if (res.status === 401 && req.headers.has('authorization')) it.ended = new TextDecoder().decode(body);
					if (it.ms) await Bun.sleep(it.ms / 2);
					return new Response(res.status === 204 ? null : body, { status: res.status, headers: res.headers });
				} catch {
					return new Response(null, { status: 502 });
				}
			}
		});
	};
	open();
	return Object.assign(it, { open, close: () => (server?.stop(true), (server = undefined)) });
}
export type Way = ReturnType<typeof way>;

// ==== a phone ======================================================================================

export let bad = 0;
let step = '';
export function so(is: unknown, what: string) {
	if (is) return true;
	bad++;
	console.log(`  ✗ ${step}: ${what}`);
	return false;
}
export interface Said { event: string | null; who: string; said: string; text: string | null; file: string | null; bytes: number; lasts: number; mine: boolean; edited: boolean; sending: boolean; failed: boolean; reply: string | null; thread: number; reactions: { key: string; count: number; mine: boolean }[]; readers: string[]; mentions: string[]; media: string | null }
export interface You { are: string; why: string | null; id: string | null; device: string | null; name: string | null; syncing: boolean; offline: boolean; verified: number; others: number; recovery: string }
/** What belongs together: where it goes wrong the rest of it is left out, and the next goes on. */
async function part(what: string, go: () => Promise<void>) {
	if (process.env.ONLY && !what.includes(process.env.ONLY)) return;
	const from = Date.now();
	try {
		await go();
		console.log(`    ${what}, ${((Date.now() - from) / 1000).toFixed(0)} s`);
	} catch (e) {
		so(false, `${what}: ${(e as Error).message}`);
		for (const p of phones) await p.home().catch(() => {});
	}
}
const phones = new Set<Phone>();
export class Phone {
	private p!: Bun.Subprocess<'pipe', 'pipe', 'pipe'>;
	private rest = '';
	private lines: string[] = [];
	private waits?: () => void;
	private turn: Promise<unknown> = Promise.resolve();
	private shots = 0;
	readonly dir: string;
	errors = '';
	constructor(readonly name: string, readonly by: Way) {
		this.dir = join(folder, name);
		mkdirSync(join(this.dir, 'tmp'), { recursive: true });
		mkdirSync(join(this.dir, 'home/Library/Preferences'), { recursive: true });
	}
	/** Started, as by a touch of its icon. */
	async start() {
		const p = (this.p = Bun.spawn([process.env.CHAT_REAL ?? join(root, 'ios/build/mac/chat-real'), 'serve', join(pictures, this.name)], { cwd: root, stdin: 'pipe', stdout: 'pipe', stderr: 'pipe', env: { ...process.env, CHAT_STORE: this.dir, CFFIXED_USER_HOME: join(this.dir, 'home'), TMPDIR: join(this.dir, 'tmp') + '/' } }));
		phones.add(this);
		this.rest = '';
		this.lines = [];
		const read = async (from: ReadableStream<Uint8Array>, to: (s: string) => void) => {
			const decoder = new TextDecoder();
			for await (const chunk of from) to(decoder.decode(chunk, { stream: true }));
		};
		void read(p.stdout, (s) => {
			const all = (this.rest + s).split('\n');
			this.rest = all.pop()!;
			this.lines.push(...all);
			this.waits?.();
		});
		void read(p.stderr, (s) => (this.errors = (this.errors + s).slice(-32768)));
		void p.exited.then((code) => {
			if (this.p === p && phones.has(this)) so(false, `${this.name} fell over (${p.signalCode ?? code}): ${this.why()}`);
			this.waits?.();
		});
		await this.answer();
		return this;
	}
	/** What it said as it fell: the sanitizer's report from its beginning, or where it was. */
	private why() {
		const at = this.errors.indexOf('ERROR: AddressSanitizer'), lines = (at < 0 ? this.errors : this.errors.slice(at)).split('\n').filter((l) => l.trim());
		return (at < 0 ? lines.slice(-48) : lines.slice(0, 64)).join('\n');
	}
	private async answer() {
		const p = this.p;
		for (;;) {
			const end = this.lines.indexOf('.');
			if (end >= 0) return this.lines.splice(0, end + 1).slice(0, -1).join('\n');
			if (p.exitCode !== null || p.signalCode !== null) throw new Error(`${this.name} is gone`);
			await new Promise<void>((r) => (this.waits = r));
		}
	}
	/** One of its commands. What it answers; what went wrong is counted, unless it is `maybe`. */
	say(command: string, maybe = false): Promise<string> {
		const next = this.turn.then(async () => {
			this.p.stdin.write(`${command}\n`);
			await this.p.stdin.flush();
			const said = await this.answer();
			if (!maybe && (said.startsWith('!') || said.startsWith('nothing here is called'))) {
				await this.shot(`wrong-${bad + 1}`);
				throw new Error(`${this.name}, ${command.slice(0, 120)}: ${said}`);
			}
			return said;
		});
		this.turn = next.catch(() => {});
		return next;
	}
	private async shot(name: string) {
		this.p.stdin.write(`shot ${name}\n`);
		await this.p.stdin.flush();
		await this.answer();
	}
	picture = (name: string) => this.say(`shot ${String(++this.shots).padStart(2, '0')}-${name}`);
	sees = (words: string, seconds = 16) => this.say(`until ${seconds} ${words}`);
	loses = (words: string, seconds = 16) => this.say(`gone ${seconds} ${words}`);
	reads = async (words: string) => !(await this.say(`until 0 ${words}`, true)).startsWith('!');
	/** Touched as soon as it can be: what still comes in can be read before that. */
	async tap(what: string) {
		for (let i = 0; i < 40; i++) {
			if (!(await this.say(`tap ${what}`, true)).startsWith('nothing here is called')) return;
			await this.say('wait .1');
		}
		await this.say(`tap ${what}`);
	}
	you = async () => JSON.parse(await this.say('you')) as You;
	chats = async () => JSON.parse(await this.say('chats')) as { id: string; name: string; dm: boolean; encrypted: boolean; invite: boolean; unread: number; mentions: number; members: number; latest: string }[];
	talk = async (room: string, thread?: string) => (JSON.parse(await this.say(`talk ${room}${thread ? ` ${thread}` : ''}`)) as { ready: boolean; whole: boolean; pages: number; items: Said[] });
	async engine<T = unknown>(method: string, arg?: unknown): Promise<T> {
		const said = await this.say(`engine ${method} ${arg === undefined ? '' : JSON.stringify(arg)}`);
		return (said.startsWith('!') ? undefined : JSON.parse(said)) as T;
	}
	/** Until what it knows is so, at most so many seconds. */
	async until<T>(what: string, read: () => Promise<T | undefined | false>, seconds = 32): Promise<T> {
		const end = Date.now() + seconds * 1000;
		for (;;) {
			const is = await read();
			if (is) return is;
			if (Date.now() > end) {
				await this.say(`shot wrong-${bad + 1}`);
				throw new Error(`${this.name}: ${what}, not after ${seconds} s`);
			}
			await this.say('wait .1');
		}
	}
	/** A message of a chat that is so. */
	has = (room: string, what: string, is: (m: Said) => boolean, thread?: string, seconds = 32) => this.until(what, async () => (await this.talk(room, thread)).items.find(is), seconds);
	/** The field of the chat is touched, so that it can be written in. */
	field = () => this.tap('Message');
	/** Written and sent, as it is by hand. */
	async write(text: string, field = 'Message') {
		await this.tap(field);
		await this.say(`type ${text}`);
		await this.tap('Send');
	}
	/** From the first screen into the chats. */
	async signIn(user: string, password = PASSWORD) {
		await this.sees('Sign in');
		await this.tap('Server');
		await this.say(`type ${this.by.url}`);
		await this.tap('Sign in');
		await this.sees('Password');
		await this.say(`type ${user}`);
		await this.tap('Password');
		await this.say(`type ${password}`);
		await this.tap('Sign in');
		return this.until('signed in', async () => (await this.you()).are === 'ready' && this.you());
	}
	/** Back to the list, from wherever it is. */
	home = () => this.say('home');
	kill = () => void this.p.kill();
	/** Closed, as by a swipe up in the app switcher; its store stays. */
	async quit() {
		phones.delete(this);
		this.p.stdin.write('quit\n');
		await this.p.stdin.flush();
		await Promise.race([this.p.exited, Bun.sleep(8192)]);
		this.p.kill();
	}
}

// ==== the steps ====================================================================================

export const steps: Record<string, () => Promise<void>> = {};
export async function main() {
	const wanted = process.argv.slice(2);
	folder = mkdtempSync(join(tmpdir(), 'chat-real-'));
	pictures = process.env.KEEP ?? join(folder, 'pictures');
	const server = await homeserver();
	hs = server.url;
	for (const signal of ['SIGINT', 'SIGTERM', 'SIGHUP'] as const)
		process.on(signal, async () => {                          // given up: what it made goes all the same
			for (const p of phones) p.kill();
			await server.stop();
			rmSync(folder, { recursive: true, force: true });
			process.exit(1);
		});
	try {
		for (const [name, go] of Object.entries(steps)) {
			if (wanted.length ? !wanted.includes(name) : name === "look") continue;
			step = name;
			const from = Date.now(), before = bad;
			try {
				await go();
			} catch (e) {
				so(false, `${(e as Error).stack ?? e}`);
			}
			for (const p of [...phones]) await p.quit().catch(() => {});
			console.log(`${bad === before ? '✓' : '✗'} ${name}, ${((Date.now() - from) / 1000).toFixed(0)} s`);
		}
	} finally {
		for (const p of [...phones]) await p.quit().catch(() => {});
		await server.stop();
		rmSync(folder, { recursive: true, force: true });
	}
	process.exit(bad ? 1 : 0);
}

/** What the held message can be told: “Reply”, “Thread”, “Edit”. */
async function held(p: Phone, message: string, does: string) {
	await p.sees(message);
	await p.say(`hold ${message} .7`);
	await p.say('drop');
	await p.tap(does);
}
/** Two or three who know each other, signed in on the screen. */
async function together(names: string[]) {
	const all: Phone[] = [];
	for (const n of names) {
		await account(n);
		all.push(await new Phone(n, way()).start());
	}
	await Promise.all(all.map(async (p) => {
		await p.signIn(p.name);
		await p.engine('setDisplayName', p.name[0].toUpperCase() + p.name.slice(1));
	}));
	return all;
}
/** A chat made on the screen: with one, or with more, and then it may have a name. */
async function invites(p: Phone, others: string[], name?: string) {
	const known = new Set((await p.chats()).map((c) => c.id));
	await p.tap('New chat');
	const many = others.length > 1;
	if (many) await p.tap('New group');
	for (const o of others) {
		await p.tap('Name or @address');
		await p.say(`type @${o}:test.local`);
		await p.sees(`@${o}:test.local`);
		await p.say('wait .6');
		await p.tap(o);
	}
	if (name) {
		await p.tap('Group name');
		await p.say(`type ${name}`);
	}
	await p.tap(many ? 'Start group' : 'Start chat');
	return (await p.until('the new chat is there', async () => (await p.chats()).find((c) => !known.has(c.id))))?.id ?? '';
}
async function joins(p: Phone, room: string) {
	await p.until('the invitation is there', async () => (await p.chats()).find((c) => c.id === room && c.invite));
	await p.tap('Join');
	await p.until('it joined', async () => (await p.chats()).find((c) => c.id === room && !c.invite));
}
const same = (text: string) => (m: Said) => m.text === text;

steps.talks = async () => {
	const [jules, mira, tobi] = await together(['jules', 'mira', 'tobi']);
	const two = await invites(jules, ['mira']);
	await jules.picture('new chat');
	await joins(mira, two);
	so((await jules.chats()).find((c) => c.id === two)?.encrypted, 'the chat of two is encrypted');
	so((await jules.chats()).find((c) => c.id === two)?.dm, 'and is one of two');

	await part('both ways', async () => {
	await jules.say(`go ${two}`);
	await mira.say(`go ${two}`);
	await jules.write('Hello from jules');
	await mira.has(two, 'the first message', same('Hello from jules'));
	await mira.sees('Hello from jules');
	await mira.write('And hello back');
	await jules.sees('And hello back');
	await jules.has(two, 'it went', (m) => m.text === 'Hello from jules' && !m.sending && !m.failed);
	});
	await part('corrected, reacted to, answered, in a thread and deleted', async () => {
	await held(jules, 'Hello from jules', 'Edit');
	await jules.say('type Hello from jules, corrected');
	await jules.tap('Save');
	await mira.has(two, 'the correction', (m) => m.text === 'Hello from jules, corrected' && m.edited);
	await held(mira, 'Hello from jules, corrected', 'React ❤️');
	await jules.has(two, 'the reaction', (m) => m.reactions.some((r) => r.key === '❤️' && !r.mine && r.count === 1));
	await jules.picture('reaction');
	await held(mira, 'Hello from jules, corrected', 'Reply');
	await mira.write('This answers it');
	await jules.has(two, 'the answer, with what it answers', (m) => m.text === 'This answers it' && m.reply === 'Hello from jules, corrected');
	await held(jules, 'And hello back', 'Thread');
	await jules.write('Said in a thread', 'Reply in thread');
	const first = await mira.has(two, 'the thread', (m) => m.text === 'And hello back' && m.thread === 1);
	if (first?.event) {
		await mira.has(two, 'what is said in it', same('Said in a thread'), first.event);
		await mira.say(`thread ${two} ${first.event}`);
		await mira.sees('Said in a thread');
		await mira.picture('thread');
		await mira.write('Said back in the thread', 'Reply in thread');
		await jules.sees('Said back in the thread');
		await mira.say('back');
	}
	await jules.say('back');
	await jules.write('This one goes again');
	await mira.sees('This one goes again');
	await held(jules, 'This one goes again', 'Delete');
	await jules.tap('Delete for everyone');
	await mira.has(two, 'the deletion', (m) => m.said === 'deleted');
	await mira.loses('This one goes again');
	});
	await part('a photograph, a file and a voice', async () => {
	const photo = join(root, 'tests/wide.avif'), file = join(folder, 'notes.txt');
	await Bun.write(file, 'What was written down.\n'.repeat(100));
	await jules.say(`attach ${two} ${photo}`);
	await jules.field();
	await jules.say('type With words to it');
	await jules.tap('Send');
	const seen = await mira.has(two, 'the photo', (m) => m.said === 'image' && !!m.media);
	so(seen?.text === 'With words to it', `its words came with it: ${seen?.text}`);
	await mira.say('wait 2');
	await mira.picture('photo');
	await jules.say(`attach ${two} ${file}`);
	await jules.tap('Send');
	const got = await mira.has(two, 'the file', (m) => m.said === 'file');
	so(got?.bytes === 2300, `the file is as large as it was: ${got?.bytes}`);
	await jules.say('hold Record a voice message 1.6');
	await jules.say('drop');
	const voice = await mira.has(two, 'the voice message', (m) => m.said === 'voice');
	so(voice && voice.lasts > 1000, `it lasts: ${voice?.lasts}`);
	await mira.say('wait 1');
	await mira.picture('voice');
	await jules.picture('voice');
	});
	await part('three of them, and somebody is named', async () => {
	await jules.say('back');
	const three = await invites(jules, ['mira', 'tobi'], 'The three');
	await mira.say('back');
	await Promise.all([joins(mira, three), joins(tobi, three)]);
	await jules.say(`go ${three}`);
	await tobi.say(`go ${three}`);
	await jules.until('they are in it', async () => (await jules.chats()).find((c) => c.id === three && c.members === 3));
	await jules.field();
	await jules.say('type Listen, @mi');
	await jules.sees('Mira');
	await jules.picture('mention');
	await jules.tap('Mira');
	await jules.tap('Send');
	const named = await mira.has(three, 'she is named', (m) => m.mentions.includes('@mira:test.local'));
	so((await mira.chats()).find((c) => c.id === three)?.mentions === 1, 'and her list says so');
	await mira.picture('named');
	await tobi.has(three, 'tobi has it too', (m) => m.text === named?.text);
	await tobi.write('From tobi to both');
	await Promise.all([jules.sees('From tobi to both'), mira.has(three, 'tobi’s words', same('From tobi to both'))]);
	});
	await part('closed and opened, without the server', async () => {
	const shape = async () => (await mira.talk(two)).items.map((m) => [m.event, m.said, m.text, m.reactions.length, m.thread]);
	const before = await shape();
	await mira.quit();
	mira.by.close();
	await mira.start();
	await mira.until('her account opened', async () => (await mira.you()).are === 'ready');
	const after = await shape();
	so(JSON.stringify(before) === JSON.stringify(after), `after a start without a network it is as it was:\n${JSON.stringify(before)}\n${JSON.stringify(after)}`);
	so(!after.some((m) => m[1] === 'locked'), 'and all of it can be read');
	await mira.say(`go ${two}`);
	await mira.sees('Record a voice message');
	await mira.say('wait 1');
	await mira.picture('opened again');
	mira.by.open();
	await jules.say('back');
	await jules.say(`go ${two}`);
	await jules.write('And it goes on');
	await mira.sees('And it goes on', 45);
	});
};

interface Trust { step: string; asker: string; person: boolean; emoji: string[]; qr: string; reset: number }
const trust = async (p: Phone) => JSON.parse(await p.say('trust')) as Trust;
/** Another device of `user`, signed in. */
async function device(name: string, user: string) {
	const p = await new Phone(name, way()).start();
	await p.signIn(user);
	return p;
}
/** The first page of the settings opened, then those that lead on from it. */
async function settings(p: Phone, ...pages: string[]) {
	await p.say('settings');
	for (const one of pages) await p.tap(one);
}
const leaves = (p: Phone) => p.home();
/** What Security says of this device. */
async function says(p: Phone, what: string) {
	await leaves(p);
	await settings(p, 'Privacy and security');
	await p.sees(what);
	await leaves(p);
}
/** `b` asks to be verified, and `a` has it on the screen. */
async function asksFor(b: Phone, a: Phone) {
	await leaves(b);
	await settings(b, 'Privacy and security', 'Use another device');
	await a.sees('Continue only if you’re signing in on it now');
	await b.sees('Open Chat on your other device');
	await a.say('wait 1.2');
}

steps.verifying = async () => {
	await account('vera');
	const a = await device('vera-a', 'vera');
	await a.until('the first device is trusted from the start', async () => (await a.you()).verified === 1);
	await says(a, 'This iPhone is trusted');
	const b = await device('vera-b', 'vera');
	await b.until('the second isn’t yet, and knows of the first', async () => ((y) => y.verified === 0 && y.others === 1)(await b.you()));

	await part('refused there', async () => {
		await asksFor(b, a);
		await a.picture('asked');
		await a.tap('Ignore');
		await b.sees('Verification stopped');
		await b.picture('refused');
		await b.tap('Close');
		await says(b, 'This iPhone isn’t trusted yet');
	});
	await part('given up here', async () => {
		await asksFor(b, a);
		await a.tap('Continue');
		await a.sees('Scan this with your other device');
		await a.picture('ready');
		await b.sees('Compare emoji');
		await b.tap('Close');
		await b.tap('Stop');
		await a.sees('Verification stopped');
		await a.tap('Close');
		await says(b, 'This iPhone isn’t trusted yet');
	});
	await part('not the same emoji', async () => {
		await asksFor(b, a);
		await a.tap('Continue');
		await b.sees('Compare emoji');
		await b.tap('Compare emoji');
		await a.sees('Do these match?');
		await b.sees('Do these match?');
		await a.tap('They don’t match');
		await b.until('it isn’t verified by that', async () => ['differs', 'cancelled', 'failed'].includes((await trust(b)).step));
		await b.picture('differs');
		await b.tap('Close');
		await leaves(a);
		await says(b, 'This iPhone isn’t trusted yet');
	});
	await part('by emoji', async () => {
		await asksFor(b, a);
		await a.tap('Continue');
		await b.sees('Compare emoji');
		await b.tap('Compare emoji');
		await Promise.all([a.sees('Do these match?'), b.sees('Do these match?')]);
		const [mine, yours] = await Promise.all([trust(a), trust(b)]);
		so(mine.emoji.length === 7 && mine.emoji.join() === yours.emoji.join(), `seven, and the same on both: ${mine.emoji.join(' ')} · ${yours.emoji.join(' ')}`);
		await a.picture('emoji');
		await Promise.all([a.say('wait 1.2'), b.say('wait 1.2')]);
		await a.tap('They match');
		await b.tap('They match');
		await Promise.all([a.sees('can now read your encrypted messages'), b.sees('This iPhone can now read your encrypted messages')]);
		await b.picture('verified');
		await Promise.all([a.tap('Done'), b.tap('Done')]);
		await b.until('it knows that', async () => (await b.you()).verified === 1);
		await says(b, 'This iPhone is trusted');
	});
	const c = await device('vera-c', 'vera');
	await c.until('a third isn’t verified', async () => (await c.you()).verified === 0);
	await b.quit();
	await part('by a code', async () => {
		await asksFor(c, a);
		await a.tap('Continue');
		const { qr } = await a.until('a code to show', async () => ((t) => (t && t.qr ? t : undefined))(await trust(a)));
		await c.sees('Scan its code');
		await c.say(`scans ${Buffer.from('https://example.org/something else').toString('hex')}`);
		await c.tap('Scan its code');
		await c.sees('Scan its code');                 // that one was none: it can be tried again
		await c.picture('no code');
		await c.say(`scans ${qr}`);
		await c.tap('Scan its code');
		await a.sees('Did you just scan this?');
		await a.picture('scanned');
		await a.say('wait 1.2');
		await a.tap('Yes, it was me');
		await Promise.all([a.sees('can now read your encrypted messages'), c.sees('This iPhone can now read your encrypted messages')]);
		await Promise.all([a.tap('Done'), c.tap('Done')]);
		await says(c, 'This iPhone is trusted');
	});
	await part('the sessions are named', async () => {
		await settings(a, 'Devices');
		await a.sees('Other devices');
		await a.picture('sessions');
		await leaves(a);
	});
};

steps.recovery = async () => {
	await account('rita');
	await account('sam');
	const a = await device('rita-a', 'rita'), sam = await device('sam', 'sam');
	const room = await invites(a, ['sam']);
	await joins(sam, room);
	await a.say(`go ${room}`);
	await sam.say(`go ${room}`);
	await a.write('Before there was a key');
	await sam.sees('Before there was a key');
	await sam.write('An answer from then');
	await a.sees('An answer from then');
	await leaves(a);
	let key = '';
	await part('a key is made', async () => {
		await settings(a, 'Privacy and security');
		await a.sees('Off');
		await a.tap('Recovery key');
		await a.picture('set up');
		await a.tap('Make a recovery key');
		await a.sees('This is your recovery key');
		await a.picture('made');
		key = await a.say('key');
		so(key.replaceAll(' ', '').length >= 48, `it is one: ${key.length} letters`);
		so((await a.say('words')).includes(key.split(' ')[1]), 'it can be read, to be written down');
		await a.tap('Copy');
		so((await a.say('hostdid')).includes('copy secret'), 'it is copied as a secret');
		await a.tap('Done');
		await says(a, 'On');
	});
	const b = await device('rita-b', 'rita');
	await part('a new device can’t read what was, and says so', async () => {
		await b.until('it knows that it isn’t verified', async () => ((y) => y.verified === 0 && y.recovery === 'incomplete')(await b.you()));
		await b.has(room, 'what it can’t read', (m) => m.said === 'locked');
		await b.say(`go ${room}`);
		await b.say('wait 1');
		await b.picture('locked');
		await leaves(b);
		await b.sees('Verify this device');
		await b.picture('list');
	});
	await part('a wrong key', async () => {
		await b.tap('Verify this device');
		await b.say('type EsTb AAAA BBBB CCCC DDDD EEEE FFFF GGGG HHHH JJJJ KKKK LLLL');
		await b.tap('Use this key');
		await b.sees('That isn’t your recovery key');
		await b.picture('wrong key');
		so((await b.you()).verified === 0, 'nothing is verified by it');
	});
	await part('the right one', async () => {
		await b.tap('Recovery key');
		await b.say(`type ${key}`);
		await b.tap('Use this key');
		await b.until('verified', async () => ((y) => y.verified === 1 && y.recovery === 'on')(await b.you()));
		await b.has(room, 'what was written before it', same('Before there was a key'));
		await b.has(room, 'and what was answered', same('An answer from then'));
		await leaves(b);
		await b.say(`go ${room}`);
		await b.sees('Before there was a key');
		await b.picture('read');
		so(!(await b.reads('Verify this device')), 'it isn’t asked for any more');
		await b.write('From the new device');
		await sam.sees('From the new device');
		await says(b, 'On');
	});
	await b.quit();
	let next = '';
	await part('another key in place of the old', async () => {
		await settings(a, 'Privacy and security', 'Recovery key', 'Replace key');
		so(!(await a.say('key')), 'not at the first touch');
		await a.tap('Replace key');
		await a.sees('This is your recovery key');
		next = await a.say('key');
		so(next && next !== key, 'it is another');
		await a.tap('Copy');
		await a.tap('Done');
		await leaves(a);
	});
	const c = await device('rita-c', 'rita');
	await part('the old key opens nothing, the new one does', async () => {
		await c.sees('Verify this device', 32);
		await c.tap('Verify this device');
		await c.say(`type ${key}`);
		await c.tap('Use this key');
		await c.sees('That isn’t your recovery key');
		await c.tap('Recovery key');
		await c.say(`type ${next}`);
		await c.tap('Use this key');
		await c.until('verified', async () => (await c.you()).verified === 1);
		await c.has(room, 'all that was said', same('Before there was a key'));
	});
};

/** The devices an account has, as the server says; the one that asks is gone again before that. */
async function devices(user: string) {
	const { access_token, device_id } = (await (await fetch(`${hs}/_matrix/client/v3/login`, { method: 'POST', body: JSON.stringify({ type: 'm.login.password', identifier: { type: 'm.id.user', user }, password: PASSWORD }) })).json()) as { access_token: string; device_id: string };
	const headers = { authorization: `Bearer ${access_token}` };
	const all = ((await (await fetch(`${hs}/_matrix/client/v3/devices`, { headers })).json()) as { devices: { device_id: string }[] }).devices.map((d) => d.device_id).filter((d) => d !== device_id);
	await fetch(`${hs}/_matrix/client/v3/logout`, { method: 'POST', headers, body: '{}' });
	return all;
}
const stores = (p: Phone) => { try { return readdirSync(join(p.dir, 'chat')); } catch { return []; } };
const no = (body: object, status = 401) => new Response(JSON.stringify(body), { status, headers: { 'content-type': 'application/json' } });

steps.identity = async () => {
	await account('ida');
	await account('ned');
	const a = await device('ida-a', 'ida'), ned = await device('ned', 'ned');
	const room = await invites(a, ['ned']);
	await joins(ned, room);
	await a.say(`go ${room}`);
	await a.write('From before the reset');
	await ned.has(room, 'it came', same('From before the reset'));
	await leaves(a);
	await settings(a, 'Privacy and security', 'Recovery key', 'Make a recovery key');
	await a.sees('This is your recovery key');
	const old = await a.say('key');
	await a.tap('Copy');
	await a.tap('Done');
	await leaves(a);
	const b = await device('ida-b', 'ida');
	await b.sees('Verify this device', 32);
	await b.tap('Verify this device');
	await b.say(`type ${old}`);
	await b.tap('Use this key');
	await b.until('verified', async () => (await b.you()).verified === 1);
	await leaves(b);

	await part('said before, and given up in the middle', async () => {
		await settings(a, 'Privacy and security', 'Start over', 'Start over');
		await a.sees('Encrypted messages that aren’t backed up can’t be read any more');
		so((await trust(a)).reset === 0, 'nothing goes at the first touch');
		await a.tap('Start over');
		await a.sees('asks for your password');
		await a.picture('password');
		await a.tap('Cancel');
		await a.until('it is over', async () => (await trust(a)).reset === 0);
		await leaves(a);
		so(((y) => y.verified === 1 && y.recovery === 'on')(await a.you()), 'and all is as it was');
		so((await b.you()).verified === 1, 'also on the other device');
	});
	await part('by password, a wrong one first', async () => {
		await settings(a, 'Privacy and security', 'Start over', 'Start over', 'Start over');
		await a.sees('asks for your password');
		await a.tap('Password');
		await a.say('type not that one');
		await a.tap('Continue');
		await a.until('it is asked for again', async () => (await trust(a)).reset === 2);
		await a.picture('wrong password');
		await a.tap('Password');
		await a.say(`type ${PASSWORD}`);
		await a.tap('Continue');
		await a.until('it went through', async () => (await trust(a)).reset === 0);
		await a.picture('reset');
		await leaves(a);
	});
	await part('what is so afterwards', async () => {
		await a.until('this device is trusted', async () => (await a.you()).verified === 1);
		await b.until('the other isn’t any more', async () => (await b.you()).verified === 0);
		const after = await a.you();
		so(after.recovery !== 'on', `the old key holds the old identity: recovery can’t be “on” (it is ${after.recovery})`);
		await settings(a, 'Privacy and security');
		await a.picture('security after');
		await leaves(a);
		await a.say(`go ${room}`);
		await a.sees('From before the reset');
		await a.write('From after the reset');
		await ned.has(room, 'he can read what comes now', same('From after the reset'));
		await leaves(a);
	});
	await part('a new key, and a new device with it', async () => {
		await settings(a, 'Privacy and security');
		await a.tap('Recovery key');
		const first = await a.reads('Make a recovery key');
		await a.tap(first ? 'Make a recovery key' : 'Replace key');
		if (!first) await a.tap('Replace key');
		await a.sees('This is your recovery key', 32);
		const next = await a.say('key');
		await a.tap('Copy');
		await a.tap('Done');
		await a.sees('On');
		await leaves(a);
		await b.quit();
		const c = await device('ida-c', 'ida');
		await c.sees('Verify this device', 32);
		await c.tap('Verify this device');
		await c.say(`type ${old}`);
		await c.tap('Use this key');
		await c.sees('That isn’t your recovery key');
		await c.tap('Recovery key');
		await c.say(`type ${next}`);
		await c.tap('Use this key');
		await c.until('verified', async () => (await c.you()).verified === 1);
		await c.has(room, 'what came after', same('From after the reset'));
		await c.has(room, 'and what was before, which that device had', same('From before the reset'));
	});
	await part('on the account’s page', async () => {
		// This server only takes a password: that it wants its page instead is put into its mouth, and what is allowed there is the password after all.
		let allowed = false;
		a.by.on = async (url, req, sent) => {
			if (req.method !== 'POST' || !url.pathname.endsWith('/keys/device_signing/upload')) return;
			const body = JSON.parse(new TextDecoder().decode(sent));
			if (!allowed) return no({ session: 'page', flows: [{ stages: ['m.oauth'] }], params: { 'm.oauth': { url: 'https://account.test.local/allow' } } });
			const again = (auth?: object) => fetch(`${hs}${url.pathname}`, { method: 'POST', headers: { authorization: req.headers.get('authorization')! }, body: JSON.stringify({ ...body, auth }) });
			const { session } = (await (await again()).json()) as { session?: string };
			return again({ type: 'm.login.password', session, identifier: { type: 'm.id.user', user: 'ida' }, password: PASSWORD });
		};
		await settings(a, 'Privacy and security', 'Start over', 'Start over', 'Start over');
		await a.sees('Allow it on your account’s page');
		so((await a.say('hostdid')).includes('page https://account.test.local/allow'), 'the page was opened');
		await a.picture('page');
		await a.say('wait 5');
		so((await trust(a)).reset === 3, 'it waits for it');
		allowed = true;
		await a.until('it went on by itself', async () => (await trust(a)).reset === 0, 16);
		a.by.on = undefined;
		await leaves(a);
		await a.until('trusted', async () => (await a.you()).verified === 1);
	});
};

steps.leaving = async () => {
	await account('lea');
	await account('leo');
	await account('pat');
	const lea = await device('lea', 'lea'), pat = await device('pat', 'pat');
	const room = await invites(lea, ['pat']);
	await joins(pat, room);
	await pat.say(`go ${room}`);
	await lea.say(`go ${room}`);
	await lea.write('Said by lea');
	await pat.sees('Said by lea');
	await leaves(lea);

	await part('the last device is warned, and signs out', async () => {
		await settings(lea, 'Sign out');
		await lea.sees('can be read on this iPhone alone');
		await lea.picture('warned');
		await lea.tap('Sign out');
		so((await lea.you()).are === 'ready', 'not at the first touch');
		await lea.tap('Sign out');
		await lea.sees('Sign in', 16);
		so(!(await lea.reads('Sign in again')), 'it was his own wish: nobody is asked back');
		await lea.until('the server knows', async () => !(await devices('lea')).length);
		await lea.until('its store is gone', async () => !stores(lea).length, 8);
	});
	await part('somebody else on the same phone', async () => {
		await lea.signIn('leo');
		await lea.say('wait 2');
		so(!(await lea.chats()).length, 'there are no chats');
		const words = await lea.say('words');
		so(!/lea|pat/i.test(words), `nothing of the one before is seen: ${words}`);
		await settings(lea, 'Notifications');
		await leaves(lea);
		await settings(lea);
		so(!/lea\b/i.test(await lea.say('words')), 'nor in the settings');
		await lea.picture('leo');
		await leaves(lea);
	});
	await part('without the server', async () => {
		lea.by.close();
		await lea.say('wait 1');
		await settings(lea, 'Sign out');
		await lea.tap('Sign out');
		await lea.tap('Sign out');
		await lea.sees('Sign in', 40);
		await lea.until('its store is gone all the same', async () => !stores(lea).length, 40);
		lea.by.open();
	});
	await part('signed in again', async () => {
		await lea.signIn('lea');
		await lea.until('the chat is there', async () => (await lea.chats()).find((c) => c.id === room));
		await lea.has(room, 'but its messages can’t be read any more', (m) => m.said === 'locked');
	});
	/** Another device of hers signs this one out, which has something nobody else has. */
	const ends = async (name: string, words: string) => {
		await lea.say(`go ${room}`);
		await lea.write(words);
		await pat.sees(words);
		await leaves(lea);
		const l = await device(name, 'lea');
		await settings(l, 'Devices');
		const many = await l.reads('Sign out all other');
		if (!many) await l.tap('Chat on iPhone');
		await l.tap(many ? 'Sign out all other' : 'Sign out');
		await l.tap(many ? 'Sign out all' : 'Sign out');
		await l.sees('asks for your password');
		await l.say(`type ${PASSWORD}`);
		await l.tap('Sign out');
		await l.until('it is alone', async () => (await devices('lea')).length === 1);
		await l.sees('Devices');
		await lea.sees('Sign in again', 40);
		so((await lea.say('you')).includes('"ended":true'), `it knows that it is for good; the server: ${lea.by.ended}`);
		so(await lea.reads('signed this iPhone out for good'), 'and says so');
		so(stores(lea).length === 1, 'nothing is deleted unasked');
		await l.quit();
	};
	await part('another device signs this one out', async () => {
		await ends('lea-b', 'What only this phone can read');
		await lea.picture('ended for good');
	});
	await part('and by signing in again it is all kept', async () => {
		await lea.tap('Sign in');
		await lea.sees('Password');
		await lea.say(`type ${PASSWORD}`);
		await lea.tap('Sign in');
		await lea.until('signed in', async () => (await lea.you()).are === 'ready');
		await lea.has(room, 'what only this phone could read', same('What only this phone can read'));
		await pat.write('Written to her afterwards');
		await lea.has(room, 'what is written to her now', same('Written to her afterwards'));
		await lea.say(`go ${room}`);
		await lea.write('And she answers');
		await pat.has(room, 'he can read her', same('And she answers'));
		await lea.picture('kept');
		await leaves(lea);
		console.log(`      ${await lea.say('you')}`);
	});
	await part('once more', () => ends('lea-c', 'What will be deleted'));
	await part('deleted when he says so', async () => {
		await lea.tap('Delete everything from this iPhone');
		await lea.sees('Delete everything of');
		await lea.picture('delete');
		await lea.tap('Cancel');
		so(stores(lea).length === 1, 'not when he doesn’t');
		await lea.tap('Delete everything from this iPhone');
		await lea.tap('Delete');
		await lea.loses('Sign in again');
		await lea.until('it is gone', async () => !stores(lea).length, 8);
	});
	await pat.quit();
};

/** The server ends the session softly: the account's device is still there, and is gone on with once somebody signs in. */
steps.softly = async () => {
	await account('sofia');
	await account('otto');
	const p = await device('sofia', 'sofia'), otto = await device('otto', 'otto');
	const room = await invites(p, ['otto']);
	await joins(otto, room);
	await otto.say(`go ${room}`);
	await p.say(`go ${room}`);
	await p.write('From before it ended');
	await otto.sees('From before it ended');
	const { device: was } = await p.you(), at = stores(p).join();
	const file = join(folder, 'waits.txt');
	await Bun.write(file, 'It waited.\n'.repeat(1000));
	await part('it ends, with something still to go', async () => {
		p.by.close();
		await p.write('Written without a network');
		await p.say(`attach ${room} ${file}`);
		await p.tap('Send');
		await p.say('wait 1');
		await p.tap('Message');
		await p.say('type Half a thought');
		await p.picture('waiting');
		p.by.on = (url, req) => {                                       // whatever it shows, also to have it renewed, until somebody signs in
			if (url.pathname.endsWith('/login') && req.method === 'POST') p.by.on = undefined;
			return req.headers.has('authorization') || url.pathname.endsWith('/refresh') ? no({ errcode: 'M_UNKNOWN_TOKEN', error: 'Your session is over', soft_logout: true }) : undefined;
		};
		p.by.open();
		await p.sees('Sign in again', 60);
		await p.picture('again');
		so(await p.reads('Your messages and keys are still here'), 'it says that nothing is lost');
		so(await p.reads('@sofia:test.local'), 'and who');
		so(stores(p).join() === at, 'nor is it');
	});
	await part('signed in again it goes on', async () => {
		await p.tap('Sign in');
		await p.sees('Password');
		await p.picture('password');
		await p.say(`type ${PASSWORD}`);
		await p.tap('Sign in');
		await p.until('signed in', async () => (await p.you()).are === 'ready');
		const now = await p.you();
		so(now.device === was, `as the same device: ${was}, ${now.device}`);
		so(stores(p).join() === at, 'in the same store');
		so(now.verified === 1, 'and still trusted');
		await p.has(room, 'what was before can be read', same('From before it ended'));
		await otto.has(room, 'what waited went', same('Written without a network'), undefined, 60);
		await otto.has(room, 'the file too', (m) => m.said === 'file' && m.bytes === 11000, undefined, 60);
		await otto.say('wait 3');
		const got = (await otto.talk(room)).items;
		so(got.filter(same('Written without a network')).length === 1 && got.filter((m) => m.said === 'file').length === 1, 'each of them once');
		await p.say(`go ${room}`);
		await p.sees('Half a thought');
		await p.picture('goes on');
	});
};

steps.network = async () => {
	await account('nora');
	await account('will');
	const nora = await device('nora', 'nora'), will = await device('will', 'will');
	const room = await invites(nora, ['will']);
	await joins(will, room);
	await will.say(`go ${room}`);
	await nora.say(`go ${room}`);
	await nora.write('While there is a network');
	await will.sees('While there is a network');
	await part('without one', async () => {
		nora.by.close();
		await nora.write('The first without');
		await nora.write('The second without');
		await nora.sees('The second without', 2);
		await nora.say('wait 3');
		await nora.picture('without');
		so(!(await nora.talk(room)).items.some((m) => m.failed), 'they wait: none has failed');
		await will.write('Said meanwhile');
		await leaves(nora);
		await nora.sees('Offline', 40);
		await nora.picture('offline');
		await nora.quit();
		await nora.start();
		await nora.until('open all the same', async () => (await nora.you()).are === 'ready');
		await nora.has(room, 'they still wait after a start', same('The second without'));
		nora.by.open();
		await will.has(room, 'the second came', same('The second without'), undefined, 60);
		const got = (await will.talk(room)).items.filter((m) => m.text?.endsWith(' without')).map((m) => m.text);
		so(got.join() === 'The first without,The second without', `once, and in their order: ${got}`);
		await nora.has(room, 'what was said meanwhile', same('Said meanwhile'), undefined, 60);
		await nora.loses('Offline');
	});
	await part('a slow one', async () => {
		nora.by.ms = 300;
		await nora.say(`go ${room}`);
		await nora.tap('Message');
		await nora.say('type Over a slow way');
		await nora.tap('Send');
		await nora.sees('Over a slow way', 0.2);
		await will.sees('Over a slow way');
		await leaves(nora);
		const at = Date.now();
		await nora.say(`go ${room}`);
		so(await nora.reads('Over a slow way'), 'a chat opens without waiting for it');
		so(Date.now() - at < 4000, 'at once');
		nora.by.ms = 0;
	});
	const big = async (mb: number, name: string) => {
		const path = join(folder, name);
		await Bun.write(path, crypto.getRandomValues(new Uint8Array(65536)));
		await Bun.$`sh -c ${`: > "${path}.all"; for i in $(seq ${mb * 16}); do cat "${path}"; done > "${path}.all"; mv "${path}.all" "${path}"`}`;
		return path;
	};
	await part('20 MiB, broken off by the background', async () => {
		await nora.say(`attach ${room} ${await big(20, 'twenty.bin')}`);
		await nora.tap('Message');
		await nora.say('type Twenty with words');
		nora.by.ms = 6000;
		await nora.tap('Send');
		await nora.say('wait 1');
		await nora.say('left 4');
		await nora.say('front off');
		await nora.say('wait 4');
		nora.by.ms = 0;
		await nora.say('left 32');
		await nora.say('front on');
		await will.has(room, 'it went by itself', (m) => m.said === 'file' && m.file === 'twenty.bin' && m.bytes === 20 << 20 && m.text === 'Twenty with words', undefined, 90);
		await will.say('wait 2');
		so((await will.talk(room)).items.filter((m) => m.file === 'twenty.bin').length === 1, 'once');
	});
	/** Sent, and the server has begun to get it: before that it is only being encrypted, which takes as long as this Mac is busy. */
	const onTheWay = async () => {
		let on = false;
		nora.by.on = async (url) => {                                 // only that is slow
			if (url.pathname.includes('/media/') && url.pathname.includes('/upload')) on = true, await Bun.sleep(32_768);
			return undefined;
		};
		await nora.tap('Send');
		await nora.until('it is on its way', async () => on, 60);
		await nora.say('wait 1');
	};
	await part('129 MiB, broken off by the background', async () => {
		await will.say(`go ${room}`);
		await will.write('Which one was it?');
		await nora.say(`go ${room}`);
		await held(nora, 'Which one was it?', 'Reply');
		await nora.say(`attach ${room} ${await big(129, 'large.bin')}`);
		await nora.tap('Message');
		await nora.say('type Large with words');
		await onTheWay();
		await nora.say('left 4');
		await nora.say('front off');
		await nora.say('wait 4');
		nora.by.on = undefined;
		await nora.say('left 32');
		await nora.say('front on');
		await nora.sees('Large with words', 32);
		await nora.say('wait 2');
		await nora.picture('back in the draft');
		so(!(await nora.talk(room)).items.some((m) => m.file === 'large.bin'), 'its row is gone');
		so(await nora.reads('Remove large.bin'), 'and it is in the draft again');
		so(await nora.reads('Cancel reply'), 'with what it answers');
		await nora.tap('Send');
		await will.has(room, 'sent anew it comes', (m) => m.file === 'large.bin' && m.bytes === 129 << 20 && m.text === 'Large with words' && m.reply === 'Which one was it?', undefined, 120);
	});
	await part('129 MiB, and the app is ended meanwhile', async () => {
		await will.say(`go ${room}`);
		await will.write('And the other?');
		await nora.say(`go ${room}`);
		await held(nora, 'And the other?', 'Reply');
		await nora.say(`attach ${room} ${await big(129, 'ended.bin')}`);
		await nora.tap('Message');
		await nora.say('type Ended with words');
		await onTheWay();
		await nora.say('left 4');
		await nora.say('front off');
		await nora.say('wait 1');
		await nora.quit();
		nora.by.on = undefined;
		await nora.start();
		await nora.until('open again', async () => (await nora.you()).are === 'ready');
		await nora.say(`go ${room}`);
		await nora.sees('Ended with words', 60);
		await nora.sees('Remove ended.bin');
		await nora.picture('back after an end');
		so(await nora.reads('Cancel reply'), 'with what it answers, too');
		await nora.tap('Send');
		await will.has(room, 'sent anew it comes', (m) => m.file === 'ended.bin' && m.bytes === 129 << 20 && m.text === 'Ended with words' && m.reply === 'And the other?', undefined, 120);
		await will.say('wait 2');
		so((await will.talk(room)).items.filter((m) => m.file === 'ended.bin').length === 1, 'once');
	});
};

steps.search = async () => {
	await account('sven');
	await account('mira2');
	const s = await device('sven', 'sven'), m = await device('mira2', 'mira2');
	await m.engine('setDisplayName', 'Mira');
	const room = await invites(s, ['mira2']);
	await joins(m, room);
	await m.say(`go ${room}`);
	await s.say(`go ${room}`);
	for (const t of ['A word about axolotls', 'Look at https://example.org/axolotl', 'Nothing of the kind']) await m.write(t);
	await s.write('My own axolotl');
	const file = join(folder, 'axolotl.txt');
	await Bun.write(file, 'x');
	await m.say(`attach ${room} ${file}`);
	await m.tap('Send');
	await m.say(`attach ${room} ${join(root, 'tests/wide.avif')}`);
	await m.tap('Send');
	await m.say('hold Record a voice message 1.6');
	await m.say('drop');
	await s.has(room, 'all of it', (x) => x.said === 'voice');
	await leaves(s);
	await part('everywhere', async () => {
		await s.tap('Search');
		await s.say('type axolotl');
		await s.sees('A word about axolotls');
		await s.sees('My own axolotl');
		await s.picture('found');
		so(!(await s.reads('Nothing of the kind')), 'and nothing else');
	});
	for (const [chip, there, not] of [['Links', 'example.org/axolotl', 'A word about'], ['Files', 'axolotl.txt', 'A word about'], ['Photos', 'Photo', 'A word about'], ['Voice', 'Voice message', 'A word about']] as const)
		await part(`only ${chip}`, async () => {
			await s.tap('Stop searching');
			await s.tap('Search');
			await s.tap(chip);
			await s.sees(there);
			await s.loses(not, 4);
			await s.picture(chip);
		});
	await part('of one person, and of a day', async () => {
		await leaves(s);
		await s.tap('Stop searching');
		await s.tap('Search');
		await s.say('type axolotl');
		await s.sees('My own axolotl');
		await s.say('type Mira');
		await s.sees('From Mira');
		await s.tap('From Mira');
		await s.say('type axolotl');
		await s.loses('My own axolotl', 8);
		await s.sees('A word about axolotls');
		await s.picture('from her');
	});
	await part('in one chat', async () => {
		await leaves(s);
		await s.say(`go ${room}`);
		await s.tap('Search');
		await s.say('wait 1');
		await s.picture('in a chat');
		await s.say('type axolotl');
		await s.sees('A word about axolotls');
		await s.tap('A word about axolotls');
		await s.say('wait 1');
		await s.picture('gone to it');
		await leaves(s);
	});
	await part('photos, links and files', async () => {
		await s.say(`info ${room}`);
		await s.tap('Photos, links and files');
		await s.say('wait 2');
		await s.picture('photos');
		for (const [kind, there] of [['Links', 'example.org/axolotl'], ['Files', 'axolotl.txt'], ['Voice', 'Voice message']]) {
			await s.tap(kind);
			await s.sees(there);
			await s.picture(kind);
		}
	});
};

/** Said on other days than today, which only the server's own seeding can. */
steps.days = async () => {
	await account('dora');
	await account('emil');
	const d = await device('dora', 'dora');
	const made = async (name: string) => {
		const { room_id: room } = await as('emil', 'POST', '/createRoom', { name, invite: ['@dora:test.local'] });
		await as('dora', 'POST', `/join/${encodeURIComponent(room)}`);
		return room;
	};
	const noon = new Date().setHours(12, 0, 0, 0), first = await made('The allotment'), other = await made('The choir');
	const ago = (n: number) => { const t = new Date(noon); t.setDate(t.getDate() - n); return t; };
	let n = 0;
	const say = (room: string, back: number, body: string) => as('emil', 'PUT', `/rooms/${encodeURIComponent(room)}/send/m.room.message/${n++}`, { msgtype: 'm.text', body }, ago(back).getTime());
	await say(first, 40, 'Pumpkins forty days ago');
	await say(first, 12, 'Pumpkins twelve days ago');
	await say(other, 12, 'We sing of pumpkins, twelve days ago');
	await say(first, 3, 'Pumpkins three days ago');
	await say(first, 1, 'Pumpkins yesterday');
	await say(first, 0, 'Pumpkins today');
	const all = ['forty days ago', 'twelve days ago', 'three days ago', 'Pumpkins yesterday', 'Pumpkins today'];
	const found = async (what: string, ...there: string[]) => {
		// What can be touched, as the chat itself is still to be read behind the sheet.
		await d.until(`${what}: ${there.length} of them`, async () => { const rows = await d.say('list'); return all.every((one) => rows.includes(one) === there.includes(one)); }, 16);
		await d.picture(what);
	};
	/** One that is further along in the row of them, which is moved by hand. */
	const chip = async (name: string) => {
		const row = (await d.say('list')).split('\n').find((l) => l.endsWith('  Photos'))!.trim().split(/\s+/).map(Number);
		await d.say(`drag 360 ${row[3] + row[5] / 2} -300 0`);
		await d.say('wait .5');
		await d.tap(name);
	};
	/** A day by its name, however this Mac writes it. */
	const touches = async (t: Date) => {
		const month = t.toLocaleDateString('en-GB', { month: 'long' }), day = new RegExp(`\\b${t.getDate()}\\b`);
		const label = await d.until('that day is there', async () => (await d.say('list')).split('\n').map((l) => l.slice(33).trim()).find((l) => l.includes(month) && day.test(l.replace(/\d{4}/, ''))), 8);
		await d.tap(label);
	};
	await d.has(first, 'the first of them', same('Pumpkins forty days ago'));
	await part('everywhere, from the list', async () => {
		await d.tap('Search');
		await d.say('type pumpkins');
		await found('all days', ...all);
		for (const [when, there] of [['Today', ['Pumpkins today']], ['Yesterday', ['Pumpkins yesterday']], ['Last 7 days', ['three days ago', 'Pumpkins yesterday', 'Pumpkins today']], ['Last 30 days', all.slice(1)]] as const) {
			await chip('Day');
			await d.tap(when);
			await found(when, ...there);
			await d.tap(`${when}, On`);
			await found(`${when} taken away`, ...all);
		}
	});
	await part('everywhere, a day typed', async () => {
		const then = ago(12), typed = `${then.getDate()} ${then.toLocaleDateString('en-GB', { month: 'long' })}`;
		await d.tap('Stop searching');
		await d.tap('Search');
		await d.say(`type ${typed}`);
		await touches(then);
		await found('typed', 'twelve days ago');
		await d.sees('We sing of pumpkins');
		await d.tap('Stop searching');
	});
	await part('in one chat, from the calendar', async () => {
		await leaves(d);
		await d.say(`go ${first}`);
		await d.tap('Search messages');
		await d.say('type pumpkins');
		await found('in it', ...all);
		so(!(await d.reads('We sing')), 'nothing of the other chat');
		await chip('Day');
		await d.tap('Pick a day');
		await d.say('wait .6');
		await d.picture('calendar');
		await touches(ago(3));
		await found('of that day', 'three days ago');
		await d.tap('three days ago');
		await d.say('wait 1');
		await d.picture('gone to it');
		await leaves(d);
	});
};

/** As far as a Mac can: no sound is made. */
steps.voice = async () => {
	await account('vera');
	await account('hugo');
	const vera = await device('vera', 'vera'), hugo = await device('hugo', 'hugo');
	const room = await invites(vera, ['hugo']);
	await joins(hugo, room);
	await vera.say(`go ${room}`);
	const voice = async (p: Phone) => JSON.parse(await p.say('voice')) as { source: string | null; playing: boolean; ready: boolean; at: number; length: number; speed: number };
	const speaks = async (s: number) => {
		await vera.say(`hold Record a voice message ${s}`);
		await vera.say('drop');
	};
	await speaks(6);
	const said = await hugo.has(room, 'it came', (m) => m.said === 'voice');
	await hugo.say(`go ${room}`);
	const fetched = () => hugo.by.asked.filter((a) => a.includes('/media/download/')).length;
	await part('fetched, decoded, and it goes', async () => {
		const before = fetched();
		await hugo.tap('Play the voice message');
		const is = await hugo.until('it can be played', async () => { const v = await voice(hugo); return v.ready && v; });
		so(fetched() === before + 1, `asked for once: ${fetched() - before}`);
		so(is.playing && is.source === said.media, 'that one, and it goes');
		so(Math.abs(is.length * 1000 - said.lasts) < 250, `as long as it said: ${is.length} s, ${said.lasts} ms`);
		await hugo.say('wait 1');
		const on = await voice(hugo);
		so(on.at > is.at + 0.7 && on.at < is.at + 2, `it moves on as the clock does: ${is.at} ${on.at}`);
		await hugo.picture('plays');
	});
	await part('stopped, moved, faster', async () => {
		await hugo.tap('Pause');
		const a = await voice(hugo);
		await hugo.say('wait .5');
		const b = await voice(hugo);
		so(!b.playing && a.at === b.at, `it stands: ${a.at} ${b.at}`);
		await hugo.tap('Where in it');
		await hugo.say('wait .1');
		const half = await voice(hugo);
		so(Math.abs(half.at / half.length - 0.5) < 0.05, `in the middle of it: ${half.at} of ${half.length}`);
		await hugo.picture('half');
		await hugo.tap('Speed');
		const before = fetched();
		await hugo.tap('Play the voice message');
		const c = await voice(hugo);
		await hugo.say('wait 1');
		const e = await voice(hugo);
		so(e.speed === 1.5 && e.at - c.at > 1.2, `half as fast again: ${c.at} ${e.at}`);
		so(fetched() === before, 'and not fetched again');
		await hugo.until('it ends', async () => !(await voice(hugo)).playing, 8);
	});
	await part('the next one follows', async () => {
		await speaks(2);
		await hugo.until('the second came', async () => (await hugo.talk(room)).items.filter((m) => m.said === 'voice').length === 2);
		const second = (await hugo.talk(room)).items.filter((m) => m.said === 'voice')[1];
		await hugo.tap('Play the voice message#1');           // counted from the last
		await hugo.until('the first of them goes', async () => (await voice(hugo)).source === said.media && (await voice(hugo)).ready);
		await hugo.until('then the second', async () => (await voice(hugo)).source === second.media && (await voice(hugo)).ready, 16);
		await hugo.until('and then none', async () => !(await voice(hugo)).playing, 16);
	});
	await part('without the server', async () => {
		await speaks(2);
		await hugo.until('the third came', async () => (await hugo.talk(room)).items.filter((m) => m.said === 'voice').length === 3);
		const third = (await hugo.talk(room)).items.filter((m) => m.said === 'voice')[2];
		await hugo.say('wait 2');                                   // what is fetched ahead is there
		hugo.by.close();
		const rows = (await hugo.say('list')).split('\n').filter((l) => l.includes('Play the voice message')).length;
		so(rows >= 1, `it is on the screen: ${rows}`);
		await hugo.tap('Play the voice message#2');
		await hugo.until('one that was heard plays all the same', async () => (await voice(hugo)).ready, 8);
		so((await voice(hugo)).source !== third.media, 'the first of them');
		await hugo.tap('Pause');
		hugo.by.open();
	});
};

/** An account server of our own beside the homeserver: signs in on a page, and gives tokens for a code. Behind it is the real one. */
function pages(by: Way, user: string) {
	const at = `${by.url}/account`, sees = { user, mode: 'good' as 'good' | 'elsewhere' | 'refused' | 'broken' | 'no code' | 'closed', asked: [] as string[], devices: [] as string[], refreshed: 0, revoked: 0, soft: false, refuses: false };
	const codes = new Map<string, { challenge: string; device: string; client: string; back: string }>();
	const json = (body: object, status = 200) => new Response(JSON.stringify(body), { status, headers: { 'content-type': 'application/json' } });
	const tokens = (v: Record<string, unknown>) => json({ access_token: v.access_token, refresh_token: v.refresh_token, token_type: 'Bearer', expires_in: 64 });   // it is renewed from the first minute on
	by.on = async (url, req, body) => {
		const p = url.pathname, form = new URLSearchParams(p.startsWith('/account') ? new TextDecoder().decode(body) : '');
		if (p.endsWith('/v1/auth_metadata')) return json({ issuer: `${at}/`, authorization_endpoint: `${at}/authorize`, token_endpoint: `${at}/token`, registration_endpoint: `${at}/register`, revocation_endpoint: `${at}/revoke`, response_types_supported: ['code'], grant_types_supported: ['authorization_code', 'refresh_token'], code_challenge_methods_supported: ['S256'] });
		if (p.endsWith('/login') && req.method === 'GET') return json({ flows: [] });
		if (sees.soft && req.headers.has('authorization')) return json({ errcode: 'M_UNKNOWN_TOKEN', error: 'Your session is over', soft_logout: true }, 401);
		if (!p.startsWith('/account')) return undefined;
		sees.asked.push(p.slice(8));
		if (p.endsWith('/register')) {
			const c = JSON.parse(new TextDecoder().decode(body)) as { redirect_uris: string[]; client_uri: string; token_endpoint_auth_method: string };
			// As such a server checks it: an address of an app's own is the client's, read backwards.
			const own = new URL(c.client_uri).hostname.split('.').reverse().join('.');
			return c.redirect_uris.every((r) => r.startsWith(`${own}:/`)) && c.token_endpoint_auth_method === 'none' ? json({ client_id: 'made-up-client' }, 201) : json({ error: 'invalid_redirect_uri' }, 400);
		}
		if (p.endsWith('/authorize')) {
			const q = url.searchParams, back = q.get('redirect_uri')!, device = q.get('scope')!.match(/client:device:(\S+)/)?.[1];
			if (q.get('client_id') !== 'made-up-client' || q.get('response_type') !== 'code' || q.get('code_challenge_method') !== 'S256' || !device) return json({ error: 'invalid_request' }, 400);
			const code = crypto.randomUUID(), to = (with_: Record<string, string>) => new Response(null, { status: 302, headers: { location: `${back}?${new URLSearchParams(with_)}` } });
			codes.set(code, { challenge: q.get('code_challenge')!, device, client: 'made-up-client', back });
			if (sees.mode === 'closed') return new Response('Sign in here');
			if (sees.mode === 'refused') return to({ error: 'access_denied', state: q.get('state')! });
			if (sees.mode === 'no code') return to({ state: q.get('state')! });
			if (sees.mode === 'elsewhere') return to({ code, state: 'another' });
			return to({ code: sees.mode === 'broken' ? 'never-given' : code, state: q.get('state')! });
		}
		if (p.endsWith('/token') && form.get('grant_type') === 'refresh_token') {
			if (sees.refuses) return json({ error: 'invalid_grant', error_description: 'It was taken back' }, 400);
			const res = await fetch(`${hs}/_matrix/client/v3/refresh`, { method: 'POST', body: JSON.stringify({ refresh_token: form.get('refresh_token') }) });
			if (!res.ok) return json({ error: 'invalid_grant' }, 400);
			sees.refreshed++;
			return tokens((await res.json()) as Record<string, unknown>);
		}
		if (p.endsWith('/token')) {
			const c = codes.get(form.get('code') ?? '');
			codes.delete(form.get('code') ?? '');
			const proof = Buffer.from(await crypto.subtle.digest('SHA-256', new TextEncoder().encode(form.get('code_verifier') ?? ''))).toString('base64url');
			if (!c || c.challenge !== proof || c.back !== form.get('redirect_uri') || c.client !== form.get('client_id')) return json({ error: 'invalid_grant', error_description: 'The code is not valid' }, 400);
			const res = await fetch(`${hs}/_matrix/client/v3/login`, { method: 'POST', body: JSON.stringify({ type: 'm.login.password', identifier: { type: 'm.id.user', user: sees.user }, password: PASSWORD, device_id: c.device, refresh_token: true }) });
			sees.devices.push(c.device);
			sees.soft = sees.refuses = false;
			return tokens((await res.json()) as Record<string, unknown>);
		}
		if (p.endsWith('/revoke')) {
			sees.revoked++;
			if (form.get('token_type_hint') === 'access_token') await fetch(`${hs}/_matrix/client/v3/logout`, { method: 'POST', headers: { authorization: `Bearer ${form.get('token')}` } });
			return json({});
		}
		return json({ error: 'not_found' }, 404);
	};
	return sees;
}

/** Signed in on a page of the web, as matrix.org has it. */
steps.web = async () => {
	await account('wanda');
	await account('karl');
	const karl = await device('karl', 'karl'), w = await new Phone('wanda', way()).start(), page = pages(w.by, 'wanda');
	await w.say('signs page');
	await w.sees('Sign in');
	await w.tap('Server');
	await w.say(`type ${w.by.url}`);
	const tries = async (mode: typeof page.mode) => {
		page.mode = mode;
		page.asked.length = 0;
		await w.tap('Sign in');
		await w.until('the page was asked for', async () => page.asked.includes('/authorize'));
	};
	const again = async () => {
		await w.until('it is as before', async () => (await w.you()).are === 'signed out');
		await w.sees('Sign in');
		so(!stores(w).length, 'nothing is left of it');
	};
	const page_words = async () => (await w.say('words')).split('\n').map((l) => l.slice(11)).sort().join('\n');
	await part('given up: nothing is said', async () => {
		await w.say('wait .5');
		const before = await page_words();
		await tries('closed');
		await w.say('wait 1');
		await again();
		so(!page.asked.includes('/token'), 'no token was asked for');
		const after = await page_words();
		so(after === before, `the page is as it was:\n${before}\n---\n${after}`);
		await w.picture('given up');
	});
	for (const [mode, says] of [['refused', 'Sign-in was cancelled'], ['elsewhere', 'for another sign-in'], ['no code', 'had no code'], ['broken', 'The code is not valid']] as const)
		await part(`it comes back wrong: ${mode}`, async () => {
			await tries(mode);
			await w.sees(says);
			await w.picture(mode);
			await again();
			so(page.asked.includes('/token') === (mode === 'broken'), `a token is only asked for with a code: ${page.asked}`);
		});
	await part('it works', async () => {
		await tries('good');
		await w.until('signed in', async () => (await w.you()).are === 'ready');
		const is = await w.you();
		so(is.id === '@wanda:test.local', `who: ${is.id}`);
		so(is.device === page.devices[0], `the device that was asked for: ${is.device} ${page.devices}`);
		await w.picture('signed in');
		console.log(`      ${await w.say('you')}`);
	});
	const room = await invites(w, ['karl']), was = (await w.you()).device, at = stores(w).join();
	await joins(karl, room);
	await part('what it was given is renewed', async () => {
		await w.until('renewed', async () => (await w.engine('profile', '@karl:test.local'), page.refreshed > 0), 32);
		await w.say(`go ${room}`);
		await w.write('With new tokens');
		await karl.has(room, 'it goes on', same('With new tokens'));
	});
	await part('it ends softly, and goes on as the same device', async () => {
		page.soft = true;
		await w.sees('Sign in again', 60);
		await tries('closed');
		await w.say('wait 1');
		await w.sees('Sign in again');
		so(stores(w).join() === at, 'given up nothing is lost');
		await tries('good');
		await w.until('signed in', async () => (await w.you()).are === 'ready');
		const is = await w.you();
		so(is.device === was && page.devices.at(-1) === was, `the same device: ${was} ${is.device} ${page.devices}`);
		so(stores(w).join() === at, 'the same store');
		await w.has(room, 'what was before can be read', same('With new tokens'));
		await karl.say(`go ${room}`);
		await karl.write('Still there?');
		await w.has(room, 'and what is new', same('Still there?'));
	});
	await part('taken back by the account server, it says so', async () => {
		page.refuses = true;
		await w.sees('Sign in again', 64);                     // it is only told with its next request: renewed 4 s from here on, and a sync may hang for 30
		await w.picture('taken back');
		await tries('good');
		await w.until('signed in', async () => (await w.you()).are === 'ready');
		so((await w.you()).device === was && stores(w).join() === at, 'as the same device, in the same store');
	});
	await part('signed out, its tokens are given back', async () => {
		await leaves(w);
		await settings(w, 'Sign out');
		await w.sees('can be read on this iPhone alone');
		await w.tap('Sign out');
		await w.tap('Sign out');
		await w.sees('Sign in', 16);
		await w.until('both were given back', async () => page.revoked === 2, 16);
		await w.until('the server knows', async () => !(await devices('wanda')).length);
		await w.until('its store is gone', async () => !stores(w).length, 8);
	});
};

/** People who gave themselves no name, and two who gave themselves the same. */
steps.names = async () => {
	const [mira] = await together(['mira']);
	for (const n of ['olaf', 'greta', 'sam', 'samuel']) await account(n);
	const [olaf, sam, samuel] = await Promise.all(['olaf', 'sam', 'samuel'].map((n) => device(n, n)));
	for (const p of [sam, samuel]) await p.engine('setDisplayName', 'Sam');
	const words = async (p: Phone, what: string) => {
		const all = await p.say('words');
		so(!/@\w+:test/.test(all.replaceAll(/Sam \(@samu?e?l?:test\.local\)/g, '')), `${what}: nobody is called by their address:\n${all.split('\n').filter((l) => /@\w+:test/.test(l)).join('\n')}`);
		await p.picture(what);
	};
	const two = await invites(olaf, ['mira']);
	await joins(mira, two);
	await part('one without a name', async () => {
		await olaf.say(`go ${two}`);
		await olaf.write('From olaf, who has no name');
		await mira.has(two, 'it came', same('From olaf, who has no name'));
		so((await mira.chats()).find((c) => c.id === two)?.name === 'olaf', `the chat: ${(await mira.chats()).find((c) => c.id === two)?.name}`);
		await words(mira, 'list');
		await mira.say(`go ${two}`);
		await mira.sees('From olaf, who has no name');
		await words(mira, 'chat');
		await held(mira, 'From olaf, who has no name', 'Reply');
		await mira.say('wait .5');
		await words(mira, 'reply');
		await mira.write('An answer');
		await olaf.has(two, 'the answer', same('An answer'));
		await leaves(mira);
		await mira.say(`info ${two}`);
		await mira.say('wait 1');
		await leaves(mira);
	});
	const four = await invites(mira, ['olaf', 'sam', 'samuel', 'greta'], 'Two of a name');
	await leaves(olaf);
	for (const p of [olaf, sam, samuel]) await joins(p, four);
	await part('two of the same name', async () => {
		for (const p of [olaf, sam, samuel]) await p.say(`go ${four}`);
		await sam.write('I am the first');
		await samuel.write('I am the second');
		await olaf.write('And I have none');
		await mira.has(four, 'all came', same('And I have none'));
		await mira.say(`go ${four}`);
		await mira.sees('I am the second');
		await mira.sees('Sam (@sam:test.local)');
		await mira.sees('Sam (@samuel:test.local)');
		await words(mira, 'two of a name');
		await held(mira, 'I am the second', 'Reply');
		await mira.sees('Sam (@samuel:test.local)');
		await mira.write('To the second of them');
		await sam.sees('To the second of them');
		await words(sam, 'as a quote');
		await leaves(mira);
		await words(mira, 'list of both');
		await mira.tap('Search');
		await mira.say('type I have none');
		await mira.sees('And I have none');
		await words(mira, 'found');
		await mira.tap('Stop searching');
		await mira.say(`info ${four}`);
		await mira.say('wait 1');
		await mira.picture('info');
		await leaves(mira);
	});
	await part('one of them is called something else', async () => {
		await samuel.engine('setDisplayName', 'Samuel');
		await mira.say(`go ${four}`);
		await mira.sees('Samuel');
		await mira.loses('Sam (@sam:test.local)');
		await words(mira, 'told apart by their names');
	});
};

steps.long = async () => {
	await account('lou');
	await account('max');
	const lou = await device('lou', 'lou'), max = await device('max', 'max');
	const room = await invites(lou, ['max']);
	await joins(max, room);
	const MANY = Number(process.env.MANY ?? 2000);
	await part(`${MANY} messages are written`, async () => {
		for (let i = 0; i < MANY; i += 200) {
			await lou.say(`floods ${room} ${i} ${i + 100} Lou has something to say about this and that, number`);
			await max.say(`floods ${room} ${i + 100} ${i + 200} And max answers, number`);
		}
		// Written they are at once; until the last has gone takes the server a while.
		await max.has(room, 'lou’s last', (m) => !!m.text?.endsWith(`number ${MANY - 101}`), undefined, 240);
		await lou.has(room, 'max’s last', (m) => !!m.text?.endsWith(`number ${MANY - 1}`), undefined, 240);
	});
	await settings(lou, 'Privacy and security', 'Recovery key', 'Make a recovery key');
	await lou.sees('This is your recovery key', 90);
	const key = await lou.say('key');
	await lou.tap('Copy');
	await lou.tap('Done');
	const b = await device('lou-b', 'lou');
	await b.sees('Verify this device', 32);
	await b.tap('Verify this device');
	await b.say(`type ${key}`);
	await b.tap('Use this key');
	await b.until('verified', async () => (await b.you()).verified === 1, 60);
	await leaves(b);
	await part('opened on a new device', async () => {
		await b.until('its last message can be read', async () => (await b.chats()).find((c) => c.id === room)?.latest.includes(', number '));
		const seen = JSON.parse(await b.say(`opens ${room} 2`)) as { first: number; holes: number; jumps: number; rows: number };
		console.log(`      ${JSON.stringify(seen)}`);
		so(seen.first <= 1 && seen.holes === 0 && seen.jumps === 0, `it is there from the first frame, whole, and stays: ${JSON.stringify(seen)}`);
		await b.picture('opened');
	});
	await part('thrown upwards while the rest still comes', async () => {
		const t = JSON.parse(await b.say('thrown 24')) as { frames: number; holes: number; widest: number; worst: number };
		console.log(`      ${JSON.stringify(t)}`);
		so(t.holes === 0, `no hole in it: ${JSON.stringify(t)}`);
		await b.picture('thrown');
	});
	await part('found while history still comes', async () => {
		await leaves(b);
		await b.tap('Search');
		await b.say('type number 7');
		await b.sees('number 7', 60);
		await b.picture('found');
		await leaves(b);
	});
	await part('all of it is there in the end, in pages', async () => {
		await b.until('all of it is on this device', async () => (await b.talk(room)).whole, 180);
		const { pages } = await b.talk(room);
		so(pages > MANY / 512, `in pages: ${pages}`);
		await b.say(`go ${room}`);
		const t = JSON.parse(await b.say('thrown 40')) as { holes: number; worst: number };
		console.log(`      ${JSON.stringify(t)}`);
		so(t.holes === 0, `and no hole in it: ${JSON.stringify(t)}`);
		await b.picture('pages');
	});
};

steps.look = async () => {                                     // only by name: what is where, for whoever writes a step
	await Promise.all([account('jules'), account('mira')]);
	const mira = await new Phone('mira', way()).start(), jules = await new Phone('jules', way()).start();
	await Promise.all([mira.signIn('mira'), jules.signIn('jules')]);
	await jules.picture('chats');
	console.log(await jules.say('you'), '\n', await jules.say('list'));
	await jules.tap('New chat');
	console.log(await jules.say('list'));
	await jules.say('type @mira:test.local');
	await jules.say('wait 2');
	await jules.picture('new');
	console.log(await jules.say('list'));
};
if (import.meta.main) await main();
