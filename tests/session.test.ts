// Signing in for real, end to end: the app against a Tuwunel homeserver in Docker, in Chrome.
//
//   bun test tests/session.test.ts      (needs Docker, and Chrome or Playwright's Chromium)
//
// Tabs share one client, a reload restores the session, and another version's client (as after a
// deploy) waits for the store until the tabs on this one have reloaded and gone: two clients on
// one store corrupt it.
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { page, serve } from './support';

const PORT = 5397;
const APP = `http://localhost:${PORT}/`;
// A port nothing else is using (other sessions run homeservers here too).
const free = Bun.listen({ hostname: '127.0.0.1', port: 0, socket: { data() {} } });
const HS = `http://localhost:${free.port}`;
free.stop(true);
const container = 'chat-test-session';
serve(PORT, { VITE_HOMESERVER: HS });

beforeAll(async () => {
	const env = { SERVER_NAME: 'test.local', PORT: '8018', ADDRESS: '0.0.0.0', DATABASE_PATH: '/tmp/db', ALLOW_FEDERATION: 'false', TRUSTED_SERVERS: '[]', ALLOW_REGISTRATION: 'true', REGISTRATION_TOKEN: 'bench' };
	const flags = Object.entries(env).flatMap(([k, v]) => ['-e', `TUWUNEL_${k}=${v}`]);
	await Bun.spawn(['docker', 'rm', '-f', container], { stderr: 'ignore' }).exited; // left by a run that was killed
	if (await Bun.spawn(['docker', 'run', '--rm', '-d', '--name', container, '-p', `${new URL(HS).port}:8018`, ...flags, 'ghcr.io/matrix-construct/tuwunel:latest']).exited) throw new Error('docker run failed');
	const logs = Bun.spawn(['sh', '-c', `docker logs -f ${container} 2>&1`], { stdout: 'pipe' });
	let out = '';
	for await (const chunk of logs.stdout.pipeThrough(new TextDecoderStream())) if ((out += chunk).includes('Listening on')) break;
	logs.kill();
	process.env.BENCH_HS = HS;
	const { account } = await import('../bench/matrix.ts');
	await (await account('tester')).createRoom({ name: 'Hello' });
}, 120_000);

afterAll(() => Bun.spawn(['docker', 'rm', '-f', container]).exited);

const hello = (p = page) => p.locator('aside ul li', { hasText: 'Hello' }).waitFor({ timeout: 60_000 });

test('signs in, and a reload restores the session', async () => {
	await page.goto(APP);
	await page.click('button:has-text("Continue")');
	await page.fill('input[autocomplete=username]', 'tester');
	await page.fill('input[autocomplete=current-password]', 'bench-password');
	await page.press('input[autocomplete=current-password]', 'Enter');
	await hello();
	await page.reload();
	await hello();
}, 120_000);

test('a second tab shares the client', async () => {
	const second = await page.context().newPage();
	await second.goto(APP);
	await hello(second);
	await second.close();
});

test("another version's client waits for the store, and has this version's tabs reload", async () => {
	await page.evaluate(() => Object.defineProperty(document, 'hidden', { value: true }));
	const reloaded = page.waitForEvent('load');
	// The same worker at another URL, as a deploy makes it, from a page that isn't the app.
	const other = await page.context().newPage();
	await other.goto(`${APP}favicon.svg`);
	const restored = other.evaluate(
		() =>
			new Promise<void>((resolve) => {
				const w = new SharedWorker('/src/lib/worker/index.ts?v=2', { type: 'module', name: 'matrix' });
				w.port.onmessage = (e) => e.data.t === 'ev' && e.data.topic === 'session' && e.data.data.status === 'ready' && resolve();
				w.port.start();
				// The worker drops a tab once it can take the tab's own lock.
				navigator.locks.request('tab:other', () => new Promise(() => {}));
				w.port.postMessage({ t: 'hello', tabId: 'other' });
				w.port.postMessage({ t: 'sub', topic: 'session' });
			})
	);
	await reloaded;
	await page.close();
	await restored;
}, 120_000);
