// A device signed in on the version before this store (each value encrypted on its own, in
// IndexedDB or a key-value table) stays signed in when it updates: the same session and device,
// its chats read again from the server into the new store, and the old one deleted. End to end,
// against matrix.aza.network's homeserver (vmhs on azalab-1): the iPhone's engine (native), and
// the web app in Chrome, each signed in on the old version (OLD, exported from git) first.
//
//   bun test tests/upgrade.test.ts      (needs ssh to azalab-1, Rust, and Chrome or Playwright's Chromium)
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { existsSync, mkdtempSync, rmSync, symlinkSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { chromium } from '../bench/node_modules/playwright-core';
import { buildDriver, Engine, removeStores, target } from './engine-driver';
import { removeHomeservers, startHomeserver } from './homeserver';

/** The last version on the store before this one. */
const OLD = '988e117';
const root = new URL('..', import.meta.url).pathname;
const name = `chat-test-upgrade-${process.pid}`;
const work = mkdtempSync(join(tmpdir(), 'chat-upgrade-'));
const old = join(work, 'old');
const PASSWORD = 'bench-password';
const SAID = 'said before the update';
const PORT = 5398;

let HS = '';
let roomId = '';
const engines: Engine[] = [];

beforeAll(async () => {
	await Bun.$`mkdir -p ${old} && git -C ${root} archive ${OLD} sdk src static package.json vite.config.ts tsconfig.json | tar -x -C ${old}`;
	symlinkSync(join(root, 'node_modules'), join(old, 'node_modules'));
	// Its engine's own build, apart from this one's.
	const oldDriver = Bun.$`cargo build --target ${target} --example driver`.cwd(join(old, 'sdk')).env({ ...process.env, CARGO_TARGET_DIR: join(root, 'sdk/target/old') }).quiet();
	const built = buildDriver();
	HS = await startHomeserver(name, { serverName: 'test.local', registrationToken: 'bench' });
	process.env.BENCH_HS = HS;
	process.env.BENCH_SERVER_NAME = 'test.local';
	const { account } = await import('../bench/matrix.ts');
	const [ana, ben] = [await account('ana'), await account('ben')];
	roomId = await ana.createRoom({ name: 'Upgrade', invite: [ben.userId] });
	await ben.join(roomId);
	await ana.send(roomId, { msgtype: 'm.text', body: SAID });
	await Promise.all([oldDriver, built]);
}, 1_800_000);

afterAll(async () => {
	for (const e of engines) e.stop();
	removeStores();
	await removeHomeservers([name]);
	rmSync(work, { recursive: true, force: true });
});

test("the iPhone's engine, updated, opens the old store's session and reads its chats again", async () => {
	const before = new Engine({ bin: join(root, `sdk/target/old/${target}/debug/examples/driver`) });
	engines.push(before);
	await before.signIn(HS, 'ben', PASSWORD);
	await before.until('rooms', SAID);
	await before.run('close');
	before.stop();
	expect(existsSync(join(before.dir, 'chat.sqlite3'))).toBe(true);

	// This version, on the same folder and key, not signed in again.
	const after = new Engine({ dir: before.dir, key: before.key });
	engines.push(after);
	const who = await after.run('open', after.dir, after.key, null, true);
	expect(who.userId).toBe('@ben:test.local');
	await after.until('rooms', SAID);
	expect(existsSync(join(after.dir, 'chat.sqlite3'))).toBe(false);
	expect(existsSync(join(after.dir, 'store.sqlite3'))).toBe(true);
}, 300_000);

/** A Vite dev server for the app in `dir`, on PORT. */
async function serve(dir: string) {
	const server = Bun.spawn(['bunx', 'vite', 'dev', '--port', String(PORT), '--strictPort', '--bypass-lock'], {
		cwd: dir,
		env: { ...process.env, VITE_HOMESERVER: HS },
		stdout: 'pipe',
		stderr: 'ignore'
	});
	const lines = server.stdout.pipeThrough(new TextDecoderStream())[Symbol.asyncIterator]();
	for (let out = ''; !out.includes(`localhost:${PORT}`); ) {
		const next = await lines.next();
		if (next.done) throw new Error(`Vite exited: ${out}`);
		out += next.value;
	}
	void (async () => {
		while (!(await lines.next()).done);
	})();
	return server;
}

test('the web app, updated, opens the old store\'s session and reads its chats again', async () => {
	const browser = await chromium.launch({ channel: 'chrome' }).catch(() => chromium.launch());
	try {
		// One profile throughout: the same origin's storage, before and after.
		const context = await browser.newContext({ viewport: { width: 1280, height: 820 } });
		const app = `http://localhost:${PORT}/`;
		const room = (p: import('../bench/node_modules/playwright-core').Page) => p.locator('aside ul li', { hasText: 'Upgrade' }).waitFor({ timeout: 90_000 });

		const oldServer = await serve(old);
		let page = await context.newPage();
		await page.goto(app);
		await page.click('button:has-text("Continue")');
		await page.fill('input[autocomplete=username]', 'ben');
		await page.fill('input[autocomplete=current-password]', PASSWORD);
		await page.press('input[autocomplete=current-password]', 'Enter');
		await room(page);
		await Bun.sleep(3_000);
		await page.close();
		oldServer.kill();
		await oldServer.exited;

		const newServer = await serve(root);
		try {
			page = await context.newPage();
			await page.goto(app);
			// Signed in still: the chat list, not the sign-in.
			await room(page);
			expect(await page.locator('input[autocomplete=current-password]').count()).toBe(0);
			// The old store, deleted (once the old version's worker, gone with its tab, let go of it).
			const old = async () => (await page.evaluate(async () => (await indexedDB.databases()).map((d) => d.name ?? ''))).some((n) => n.endsWith('::chat'));
			for (const until = Date.now() + 15_000; (await old()) && Date.now() < until; ) await Bun.sleep(250);
			expect(await old()).toBe(false);
		} finally {
			newServer.kill();
		}
	} finally {
		await browser.close();
	}
}, 600_000);
