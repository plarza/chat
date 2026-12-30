// Runs edges.c: secrets that must be gone from memory, and a disk that is full. `bun ios/tests/edges.ts [secrets|full]`, after `cargo xtask apple --only mac` in sdk/. The
// full disk is an image of its own in a temporary folder, shown to nobody, and taken out again.
import { mkdtempSync, mkdirSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { homeserver } from './real';

const root = join(import.meta.dir, '../..'), base = join(root, '.deps/protocol/c/base'), program = join(root, 'ios/build/mac/engine/edges');
mkdirSync(join(program, '..'), { recursive: true });
const made = Bun.spawnSync([join(root, 'ios/tests/build.sh'), 'with', 'clang', '-std=gnu23', '-g', '-O1', '-Wall', '-Wextra', '-Wno-unused-parameter', '-DTEST_EDGES', '-Icore', '-I../sdk/include', `-I${base}`, `-I${root}/.deps/ui/engine/src`, 'tests/edges.c',
	'core/engine.c', 'core/rows.c', ...['base', 'json', 'snap', 'task'].map((f) => `${base}/${f}.c`), 'build/mac/libchat_engine.dylib', `-Wl,-rpath,${root}/ios/build/mac`, '-o', program], { cwd: join(root, 'ios'), stdout: 'inherit', stderr: 'inherit' });
if (made.exitCode) process.exit(1);

const { url, stop } = await homeserver();
const dir = mkdtempSync(join(tmpdir(), 'chat-edges-'));
let bad = 0;
try {
	const PASSWORD = 'Zq7-a password nobody else has-9vX';
	const all = { username: 'jules', password: PASSWORD, inhibit_login: true };
	const register = async (auth: object) => (await fetch(`${url}/_matrix/client/v3/register`, { method: 'POST', body: JSON.stringify({ ...all, auth }) })).json() as Promise<{ session?: string }>;
	const { session } = await register({});
	await register({ type: 'm.login.registration_token', token: 'real', session });
	const run = async (what: string, folder: string) => (bad += (await Bun.spawn([program, what, url, 'jules', what === 'secrets' ? '-' : PASSWORD, folder], { stdin: new Blob([PASSWORD]), stdout: 'inherit', stderr: 'inherit' }).exited) ? 1 : 0);
	const only = process.argv[2];
	if (only !== 'full') mkdirSync(join(dir, 'store')), await run('secrets', join(dir, 'store'));
	if (only !== 'secrets') {
		const image = join(dir, 'small.dmg'), disk = join(dir, 'disk');
		mkdirSync(disk);
		const hdiutil = (...a: string[]) => {
			const r = Bun.spawnSync(['hdiutil', ...a], { stdout: 'ignore', stderr: 'pipe' });
			if (r.exitCode) throw new Error(`hdiutil ${a[0]}: ${r.stderr}`);
		};
		hdiutil('create', '-size', '64m', '-fs', 'APFS', '-volname', 'chat-edges', image);
		hdiutil('attach', image, '-nobrowse', '-noautoopen', '-mountpoint', disk);
		try {
			await run('full', disk);
		} finally {
			hdiutil('detach', disk, '-force');
		}
	}
} finally {
	rmSync(dir, { recursive: true, force: true });
	await stop();
}
process.exit(bad ? 1 : 0);
