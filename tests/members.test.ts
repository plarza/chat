// A room's members, and the app coming back after the machine slept, end to end: the app against
// matrix.aza.network's homeserver (vmhs, run on azalab-1 by tests/homeserver.ts), in Chrome.
//
//   bun test tests/members.test.ts      (needs ssh to azalab-1, and Chrome or Playwright's Chromium)
//
// Someone else's encrypted group, whose members this device has never fetched: opening Members
// lists them, every time it's opened. Then the connections the app had open go dead without a
// word, as they do when a laptop sleeps mid long-poll: the app notices on its own, and new
// messages and the members come through again, with no reload.
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { freePort, removeHomeservers, startHomeserver } from './homeserver';
import { page, serve } from './support';

const PORT = 5397;
const APP = `http://localhost:${PORT}/`;
const name = `chat-test-members-${process.pid}`;

/**
 * Between the app and the homeserver: `sleep()` makes every connection open now go silent for
 * good, sending nothing either way and never closing, while new ones work.
 */
function sleepyProxy(target: URL) {
	type Pair = { upstream?: Bun.Socket<undefined>; queued: Uint8Array[]; dead: boolean };
	const pairs = new Set<Pair>();
	const server = Bun.listen<Pair>({
		hostname: '127.0.0.1',
		port: freePort(),
		socket: {
			async open(client) {
				const pair: Pair = { queued: [], dead: false };
				client.data = pair;
				pairs.add(pair);
				pair.upstream = await Bun.connect({
					hostname: target.hostname,
					port: Number(target.port),
					socket: {
						data(_, chunk) {
							if (!pair.dead) client.write(chunk);
						},
						close() {
							if (!pair.dead) client.end();
						}
					}
				});
				for (const chunk of pair.queued.splice(0)) pair.upstream.write(chunk);
			},
			data(client, chunk) {
				const pair = client.data;
				if (process.env.PROXY_LOG) console.log(Date.now() % 1e6, pair.dead ? 'DEAD' : 'live', new TextDecoder().decode(chunk.subarray(0, 90)).split('\r\n')[0]);
				if (pair.dead) return;
				if (pair.upstream) pair.upstream.write(chunk);
				else pair.queued.push(new Uint8Array(chunk));
			},
			close(client) {
				if (!client.data.dead) client.data.upstream?.end();
				pairs.delete(client.data);
			}
		}
	});
	return {
		url: `http://127.0.0.1:${server.port}`,
		sleep() {
			if (process.env.PROXY_LOG) console.log(Date.now() % 1e6, 'SLEEP', pairs.size);
			for (const pair of pairs) pair.dead = true;
		},
		stop: () => server.stop(true)
	};
}

let HS = '';
let proxy: ReturnType<typeof sleepyProxy>;
let jakob: Awaited<ReturnType<typeof import('../bench/matrix.ts').account>>;
let room = '';
beforeAll(async () => {
	HS = await startHomeserver(name, { serverName: 'test.local', registrationToken: 'bench' });
	process.env.BENCH_HS = HS;
	process.env.BENCH_SERVER_NAME = 'test.local';
	const { account } = await import('../bench/matrix.ts');
	const me = await account('tester');
	jakob = await account('jakob');
	const paris = await account('paris');
	await jakob.call('PUT', '/_matrix/client/v3/profile/@jakob:test.local/displayname', { displayname: 'Jakob' });
	await paris.call('PUT', '/_matrix/client/v3/profile/@paris:test.local/displayname', { displayname: 'Paris' });
	room = await jakob.createRoom({
		name: 'Merchants',
		invite: ['@tester:test.local', '@paris:test.local'],
		initial_state: [{ type: 'm.room.encryption', state_key: '', content: { algorithm: 'm.megolm.v1.aes-sha2' } }]
	});
	await me.join(room);
	await paris.join(room);
	await jakob.send(room, { msgtype: 'm.text', body: 'hi' });
	proxy = sleepyProxy(new URL(HS));
}, 600_000);
serve(PORT, () => ({ VITE_HOMESERVER: proxy.url }));

afterAll(() => {
	proxy?.stop();
	return removeHomeservers([name]);
}, 30_000);

const row = (text: string) => page.locator('aside li button.row', { hasText: text }).first();
const pane = () => page.getByRole('complementary', { name: 'Members' });
const membersButton = () => page.getByRole('button', { name: 'Members' }).first();

async function membersList() {
	if (!(await pane().isVisible())) await membersButton().click();
	await pane().getByText('Paris').waitFor({ timeout: 10_000 });
	await pane().getByText('Jakob').waitFor({ timeout: 10_000 });
	await membersButton().click();
	await pane().waitFor({ state: 'detached', timeout: 5_000 });
}

test('signs in', async () => {
	await page.goto(APP);
	await page.click('button:has-text("Continue")');
	await page.fill('input[autocomplete=username]', 'tester');
	await page.fill('input[autocomplete=current-password]', 'bench-password');
	await page.press('input[autocomplete=current-password]', 'Enter');
	await row('Merchants').waitFor({ timeout: 60_000 });
}, 120_000);

test("an encrypted group's members list, the first time and again", async () => {
	await row('Merchants').click();
	await membersList();
	await membersList();
}, 60_000);

test('after its connections die mid long-poll, the app carries on by itself', async () => {
	// Let the long-polls settle in, then sleep under them.
	await Bun.sleep(3000);
	proxy.sleep();
	await jakob.send(room, { msgtype: 'm.text', body: 'awake yet' });
	await page.getByRole('region', { name: 'Merchants' }).getByText('awake yet').waitFor({ timeout: 280_000 });
	await membersList();
	expect(await row('Merchants').innerText()).toContain('awake yet');
}, 330_000);
