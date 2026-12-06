// An iPhone that was signed in before Chat's own engine (on matrix-rust-sdk) stays signed in:
// the new app takes the session over, the same device, and reads its keys from the old store.
// End to end, on a simulator, against matrix.aza.network's homeserver (vmhs on azalab-1).
//
//   bun test tests/takeover.test.ts    (needs ssh to azalab-1, Xcode with an iOS 27 simulator, and Rust)
//
// The app as it was (OLD, exported from git) signs in and reads a message another account sends
// it encrypted; this app is installed over it, opens without signing in, and reads that message
// and one sent after the move.
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { cpSync, mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { buildDriver, Engine, removeStores } from './engine-driver';
import { build, engine, ios, simulator, uiTest } from './ios';
import { removeHomeservers, startHomeserver } from './homeserver';

/** The last commit whose iPhone app ran on matrix-rust-sdk. */
const OLD = '17a9be4';
const root = new URL('..', import.meta.url).pathname;
const name = `chat-test-takeover-${process.pid}`;
const work = mkdtempSync(join(tmpdir(), 'chat-takeover-'));
const BEFORE = 'Sent before the move';
const AFTER = 'Sent after the move';

/** XCUITest's results, kept: a failure's screenshots are in them. */
const results = join(tmpdir(), 'chat-ui-test-results');
let HS = '';
let sim = '';
let roomId = '';
const ana = () => engines[0];
const engines: Engine[] = [];

beforeAll(async () => {
	const driver = buildDriver();
	HS = await startHomeserver(name, { serverName: 'test.local', registrationToken: 'bench' });
	process.env.BENCH_HS = HS;
	process.env.BENCH_SERVER_NAME = 'test.local';
	const { account } = await import('../bench/matrix.ts');
	const [a, b] = [await account('ana'), await account('ben')];
	roomId = await a.createRoom({
		name: 'Takeover',
		invite: [b.userId],
		initial_state: [{ type: 'm.room.encryption', state_key: '', content: { algorithm: 'm.megolm.v1.aes-sha2' } }]
	});
	await b.join(roomId);
	await driver;
	engines.push(new Engine());
	await ana().signIn(HS, 'ana', 'bench-password');
	sim = await simulator('Chat Takeover');
}, 900_000);

afterAll(async () => {
	for (const e of engines) e.stop();
	removeStores();
	await removeHomeservers([name]);
	if (sim) await Bun.$`xcrun simctl delete ${sim}`.nothrow();
	rmSync(work, { recursive: true, force: true });
});

/** Ben's devices, as Ana's server knows them. */
async function benDevices() {
	const { account } = await import('../bench/matrix.ts');
	const a = await account('ana');
	const r = (await a.call('POST', '/_matrix/client/v3/keys/query', { device_keys: { '@ben:test.local': [] } })) as { device_keys?: Record<string, Record<string, unknown>> };
	return Object.keys(r.device_keys?.['@ben:test.local'] ?? {});
}

test('an iPhone signed in on matrix-rust-sdk stays signed in, and reads what it could', async () => {
	// The app as it was, with a UI test that signs it in.
	const old = join(work, 'old');
	await Bun.$`mkdir -p ${old} && git -C ${root} archive ${OLD} ios | tar -x -C ${old}`;
	const oldIos = join(old, 'ios');
	await engine();
	cpSync(`${ios}/build/SvtAv1Enc.xcframework`, `${oldIos}/build/SvtAv1Enc.xcframework`, { recursive: true });
	cpSync(`${root}tests/takeover/SignIn.swift`, `${oldIos}/UITests/SignIn.swift`);
	await Bun.$`xcodegen generate`.cwd(oldIos).quiet();
	await build(oldIos, join(work, 'dd-old'), sim);

	// Signed in, the old app is sent a message it reads with its own key.
	const known = new Set(await benDevices());
	const signedIn = uiTest(oldIos, join(work, 'dd-old'), sim, 'ChatUITests/SignIn/testSignsInAndReads', { TAKEOVER_HS: HS, TAKEOVER_USER: 'ben', TAKEOVER_BEFORE: BEFORE }, results);
	for (let i = 0; i < 120 && (await benDevices()).every((d) => known.has(d)); i++) await Bun.sleep(1000);
	await ana().call('send', { roomId, body: BEFORE });
	await signedIn;

	// This app, over it.
	await build(ios, join(work, 'dd-new'), sim);
	const tookOver = uiTest(ios, join(work, 'dd-new'), sim, 'ChatUITests/Takeover/testTakesOverTheSignIn', { TAKEOVER_BEFORE: BEFORE, TAKEOVER_AFTER: AFTER }, results);
	await Bun.sleep(30_000);
	await ana().call('send', { roomId, body: AFTER });
	await tookOver;
	// The same device as before: no new one.
	expect((await benDevices()).filter((d) => !known.has(d)).length).toBe(1);
}, 3_600_000);
