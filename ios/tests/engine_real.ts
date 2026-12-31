// Runs engine_test.c against a homeserver of its own: matrix.aza.network's build of vmhs, in a folder on azalab-1, on loopback there and reached through ssh, as
// tests/homeserver.ts has them. Nothing of it touches a real account. `bun ios/tests/engine_real.ts [TURNS]`, after `cargo xtask apple --only mac` in sdk/.
//   CHAT_VMHS_TEST   the program that starts one there (default: what tests/remote.sh copied last)
const program = process.env.CHAT_VMHS_TEST ?? 'bash /var/tmp/rebuild/chat/src/tests/vmhs-test.sh';
const name = `engine-c-${process.pid}`;
const config = `server_name = "test.local"

[http]
listen = "0.0.0.0:8008"
max_upload_body_bytes = 104857600
request_timeout_secs = 900

[database]
backend = "foundationdb"
fdb_cluster_file = "fdb.cluster"

[auth]
registration = "token"
registration_tokens = ["bench"]

[auth.rate_limits]
login_per_address = { burst = 100000, interval_ms = 1 }
register_per_address = { burst = 100000, interval_ms = 1 }

[media]
backend = "fs"
path = "media"
`;
// Compiled first: the homeserver needn't wait for that.
if ((await Bun.spawn(['sh', `${import.meta.dir}/engine_test.sh`, 'built'], { stdout: 'inherit', stderr: 'inherit' }).exited) !== 0) process.exit(1);
const probe = Bun.listen({ hostname: '127.0.0.1', port: 0, socket: { data() {} } });
const local = probe.port;
probe.stop(true);
const remote = 20000 + Math.floor(Math.random() * 40000);
const dir = `.cache/chat-tests/${name}`;
const serve = `cd && mkdir -p ${dir} && VMHS_CONFIG='${config}' exec ${program} ${dir} ${remote}`;
const ssh = Bun.spawn(['ssh', '-o', 'ControlPath=none', '-o', 'BatchMode=yes', '-o', 'ExitOnForwardFailure=yes', '-L', `${local}:127.0.0.1:${remote}`, 'azalab-1', serve], { stdin: 'pipe', stdout: 'ignore', stderr: 'pipe' });
let log = '';
void (async () => {
	const decoder = new TextDecoder();
	for await (const chunk of ssh.stderr) log = (log + decoder.decode(chunk, { stream: true })).slice(-4000);
})();
const HS = `http://localhost:${local}`;
let code = 1;
try {
	const until = Date.now() + 60_000;
	while (!(await fetch(`${HS}/_matrix/client/versions`).then((r) => r.ok, () => false))) {
		if (ssh.exitCode !== null || Date.now() > until) throw new Error(`no homeserver: ${log}`);
		await Bun.sleep(250);
	}
	const register = (auth: object) => fetch(`${HS}/_matrix/client/v3/register`, { method: 'POST', body: JSON.stringify({ username: 'jules', password: 'an engine test', inhibit_login: true, auth }) });
	const { session } = (await (await register({})).json()) as { session?: string };
	const made = await register({ type: 'm.login.registration_token', token: 'bench', session });
	if (!made.ok) throw new Error(`no account: ${await made.text()}`);
	const run = `${import.meta.dir}/../build/mac/engine/engine_test-${(process.env.SAN ?? 'thread').replaceAll(',', '-')}`;
	const test = Bun.spawn([run, HS, 'jules', 'an engine test', process.argv[2] ?? '100'], { stdout: 'inherit', stderr: 'inherit' });
	code = await test.exited;
} finally {
	ssh.stdin.end();
	await Promise.race([ssh.exited, Bun.sleep(10_000)]);
	ssh.kill();
	// Its own folder and nothing else.
	await Bun.spawn(['ssh', '-o', 'ControlPath=none', '-o', 'BatchMode=yes', 'azalab-1', `rm -rf ${dir}`]).exited;
}
process.exit(code);
