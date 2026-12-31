// The homeserver the tests run against: matrix.aza.network's own vmhs, the same build, run on
// azalab-1 (aza/homelab's `vmhs-test`) where production's build already is. Each
// one is a vmhs and a FoundationDB of its own in a directory on azalab-1, reached here through an
// ssh tunnel; it stops when its ssh does. A stopped one's directory is a saved world: started
// `from` it, each copy gets its own.
//
//   HOMELAB=<flake ref>    the homelab whose vmhs to run (default: its main branch on the forge)
//   CHAT_TEST_HOST=local   run them on this machine instead (a NixOS host that can build the
//                          homelab: azalab-0, say), with no ssh
//   CHAT_VMHS_TEST=<path>  a vmhs-test already built there (a homelab change not yet pushed)
//                          instead of the homelab's

const HOMELAB = process.env.HOMELAB ?? 'git+https://git.aza.network/aza/homelab';
const HOST = process.env.CHAT_TEST_HOST ?? 'azalab-1';
const LOCAL = HOST === 'local';
// Unattended runs can require an existing multiplexed connection. If it
// disappears, fail without starting a new connection or asking an agent.
const sshOptions = process.env.CHAT_TEST_SSH_MASTER_ONLY
	? ['-o', 'BatchMode=yes', '-o', 'IdentityAgent=none', '-o', 'ProxyCommand=false']
	: [];
/** A command run where the homeservers are: through ssh, or here (from the home directory, as ssh's are). */
const there = (script: string) => (LOCAL ? ['bash', '-c', `cd && ${script}`] : ['ssh', ...sshOptions, HOST, script]);
/** Where the homeservers' directories are on azalab-1. */
const ROOT = '.cache/chat-tests';

/** Runs `script` on azalab-1, able to fetch the forge's private repositories (here, with git's own credentials). */
async function onHost(script: string) {
	if (LOCAL) {
		const out = await Bun.$`bash -c ${`cd && ${script}`}`.text();
		return out.trim();
	}
	const token = (await Bun.$`security find-generic-password -s git.aza.network-api -w`.text()).trim();
	const p = Bun.spawn(['ssh', ...sshOptions, HOST, `read -r t; export GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0="url.https://claude:$t@git.aza.network/.insteadOf" GIT_CONFIG_VALUE_0=https://git.aza.network/; ${script}`], {
		stdin: new Blob([`${token}\n`]),
		stdout: 'pipe',
		stderr: 'pipe'
	});
	const [out, err, code] = await Promise.all([new Response(p.stdout).text(), new Response(p.stderr).text(), p.exited]);
	if (code) throw new Error(`on ${HOST}: ${script}\n${err.slice(-3000)}`);
	return out.trim();
}

let program: Promise<string> | undefined;
/** vmhs-test on azalab-1, built there from the homelab if it isn't already (or `CHAT_VMHS_TEST`). */
const vmhsTest = () =>
	(program ??= process.env.CHAT_VMHS_TEST
		? Promise.resolve(process.env.CHAT_VMHS_TEST)
		: onHost(`nix build --refresh --no-link --print-out-paths '${HOMELAB}#vmhs-test'`).then((p) => `${p}/bin/vmhs-test`));

/** A port nothing else is using here (other sessions run homeservers too). */
export function freePort() {
	const free = Bun.listen({ hostname: '127.0.0.1', port: 0, socket: { data() {} } });
	const port = free.port;
	free.stop(true);
	return port;
}

export interface Homeserver {
	serverName: string;
	registrationToken: string;
	/** An application service's registration (YAML), for seeding as anyone at any time. */
	appservice?: string;
	/** How long an access token lasts (production's is five minutes): short, clients refresh all the time. */
	accessTokenLifetimeSecs?: number;
}

/** vmhs.toml, as matrix.aza.network has it (aza/homelab modules/apps/matrix.nix) where it applies. */
function config(hs: Homeserver) {
	return `server_name = "${hs.serverName}"

[http]
listen = "0.0.0.0:8008"
max_upload_body_bytes = 104857600
request_timeout_secs = 900

[database]
backend = "foundationdb"
fdb_cluster_file = "fdb.cluster"

[auth]
registration = "token"
registration_tokens = ["${hs.registrationToken}"]${hs.accessTokenLifetimeSecs ? `\naccess_token_lifetime_secs = ${hs.accessTokenLifetimeSecs}` : ''}

# Every request comes through one tunnel, as no one's does in production: a test signs in and
# registers many people from one address.
[auth.rate_limits]
login_per_address = { burst = 100000, interval_ms = 1 }
register_per_address = { burst = 100000, interval_ms = 1 }

[media]
backend = "fs"
path = "media"
${hs.appservice ? '\n[appservice]\nregistration_files = ["appservice.yaml"]\n' : ''}`;
}

const running = new Map<string, Bun.Subprocess<'pipe', 'ignore', 'pipe'>>();
const sh = (s: string) => `'${s.replace(/'/g, `'\\''`)}'`;

/**
 * The last of what `ssh` wrote to stderr, read as it comes: left unread, the pipe fills (vmhs logs
 * each request) and vmhs, blocked writing to it, stops answering partway through a test.
 */
function drain(name: string, ssh: Bun.Subprocess<'pipe', 'ignore', 'pipe'>) {
	const log = { text: '', done: Promise.resolve() };
	log.done = (async () => {
		const decoder = new TextDecoder();
		for await (const chunk of ssh.stderr) log.text = (log.text + decoder.decode(chunk, { stream: true })).slice(-8000);
	})().catch(() => {});
	void ssh.exited.then(async (code) => {
		await log.done;
		if (running.get(name) === ssh) console.error(`homeserver ${name} ended (${code}):\n${log.text.slice(-3000)}`);
	});
	return log;
}

/** Waits until the homeserver at `url` answers, or its ssh has ended. */
async function ready(url: string, name: string, ssh: Bun.Subprocess<'pipe', 'ignore', 'pipe'>, log: { text: string; done: Promise<void> }, ms = 120_000) {
	const until = Date.now() + ms;
	for (;;) {
		if (await fetch(`${url}/_matrix/client/versions`).then((r) => r.ok, () => false)) return;
		if (ssh.exitCode !== null || Date.now() > until) throw new Error(`${name} never answered: ${ssh.exitCode !== null ? (await log.done, log.text) : 'timed out'}`);
		await new Promise((r) => setTimeout(r, 250));
	}
}

/**
 * Starts a homeserver called `name` (replacing one left by a killed run), new or a copy of the saved
 * world `from`; returns its URL here.
 */
export async function startHomeserver(name: string, hs: Homeserver | { from: string }): Promise<string> {
	const program = await vmhsTest();
	const dir = `${ROOT}/${name}`;
	// What a killed run left (its servers stopped with its ssh; their directories stay) goes too.
	const sweep = `find ${ROOT} -mindepth 1 -maxdepth 1 -mmin +360 ! -name '*-world' -exec rm -rf {} + 2>/dev/null;`;
	const prepare = `mkdir -p ${ROOT}; ${sweep} rm -rf ${dir} && ${'from' in hs ? `cp -a ${ROOT}/${hs.from} ${dir} && touch ${dir}` : 'true'}`;
	const env = 'from' in hs ? '' : `VMHS_CONFIG=${sh(config(hs))} ${hs.appservice ? `VMHS_APPSERVICE=${sh(hs.appservice)}` : ''}`;
	for (let attempt = 0; ; attempt++) {
		const local = freePort();
		// A port taken on azalab-1 ends the ssh (ExitOnForwardFailure only covers this side) or
		// pasta: another is tried.
		const remote = 20000 + Math.floor(Math.random() * 40000);
		const serve = `${prepare} && ${env} exec ${program} ${dir} ${LOCAL ? local : remote}`;
		const ssh = Bun.spawn(LOCAL ? there(serve) : ['ssh', ...sshOptions, '-o', 'ControlPath=none', '-o', 'ExitOnForwardFailure=yes', '-L', `${local}:127.0.0.1:${remote}`, HOST, serve], {
			stdin: 'pipe',
			stdout: 'ignore',
			stderr: 'pipe'
		});
		running.set(name, ssh);
		const log = drain(name, ssh);
		const url = `http://localhost:${local}`;
		try {
			await ready(url, name, ssh, log);
			return url;
		} catch (e) {
			await stopHomeserver(name);
			if (attempt >= 2) throw e;
		}
	}
}

/** Stops it, with everything it wrote written out; its directory stays, for `saveWorld`. */
export async function stopHomeserver(name: string) {
	const ssh = running.get(name);
	if (!ssh) return;
	running.delete(name);
	ssh.stdin.end();
	const timeout = setTimeout(() => ssh.kill(), 32_768);
	try {
		await ssh.exited;
	} finally {
		clearTimeout(timeout);
	}
}

/** Keeps a stopped homeserver's directory as the saved world `as`. */
export async function saveWorld(name: string, as: string) {
	await Bun.$`${there(`rm -rf ${ROOT}/${as} && mv ${ROOT}/${name} ${ROOT}/${as}`)}`.quiet();
}

/** Stops homeservers and deletes their directories on azalab-1. */
export async function removeHomeservers(names: string[]) {
	await Promise.all(names.map(stopHomeserver));
	if (names.length) await Bun.$`${there(`cd ${ROOT} 2>/dev/null && rm -rf ${names.join(' ')}`)}`.quiet().nothrow();
}

// `bun tests/homeserver.ts <name> <server name> <registration token>`: one for the benchmark
// (bench/README.md) or by hand. Prints its URL, and runs until interrupted.
if (import.meta.main) {
	const [name = 'chat-homeserver', serverName = 'bench.local', registrationToken = 'bench'] = process.argv.slice(2);
	console.log(await startHomeserver(name, { serverName, registrationToken }));
	process.on('SIGINT', () => void removeHomeservers([name]).then(() => process.exit(0)));
}
