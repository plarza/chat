// A production browser and the native engine exchange messages for multiple
// token lifetimes on an isolated vmhs. Run from the project root after a build.
import assert from 'node:assert/strict';
import { statSync } from 'node:fs';
import { join } from 'node:path';
import { chromium, type Browser, type Page } from 'playwright-core';
import { buildDriver, Engine, removeStores } from '../tests/engine-driver.ts';
import { freePort, removeHomeservers, startHomeserver } from '../tests/homeserver.ts';
import { account, PASSWORD } from './matrix.ts';
import { serveApp } from './serve.ts';

const [dir = 'build', rounds = '8', cadence = '65536'] = process.argv.slice(2);
const count = Number(rounds), period = Number(cadence);
assert(Number.isSafeInteger(count) && count > 0 && Number.isSafeInteger(period) && period >= 0);
assert(statSync(join(dir, 'index.html')).isFile());
const name = `chat-soak-${process.pid}`;
const port = freePort();
const url = `http://localhost:${port}/`;
const app = await serveApp(dir, port);
let browser: Browser | undefined;
let native: Engine | undefined;
const errors: string[] = [];
let phase = 'setup';

async function open(p: Page) {
	await p.locator('aside [data-room-key]', { hasText: 'Soak' }).first().click();
	await p.locator('section textarea').waitFor();
}

try {
	const built = buildDriver();
	const hs = process.env.BENCH_HS = await startHomeserver(name, {
		serverName: 'test.local', registrationToken: 'bench', accessTokenLifetimeSecs: 128
	});
	process.env.BENCH_SERVER_NAME = 'test.local';
	await built;
	const [ana, ben] = await Promise.all([account('ana'), account('ben')]);
	const roomId = await ana.createRoom({
		name: 'Soak', invite: [ben.userId],
		initial_state: [{ type: 'm.room.encryption', state_key: '', content: { algorithm: 'm.megolm.v1.aes-sha2' } }]
	});
	await ben.join(roomId);
	native = new Engine();
	await native.signIn(hs, 'ben', PASSWORD);
	await native.until('rooms', '"Soak"');
	const topic = 'timeline:' + roomId;
	await native.run('subscribe', topic);

	browser = await chromium.launch();
	const context = await browser.newContext();
	context.setDefaultTimeout(65_536);
	context.on('weberror', (event) => errors.push(event.error().message));
	context.on('page', (p) => {
		p.on('crash', () => errors.push('Renderer crashed'));
		p.on('console', (m) => {
			if (m.type() === 'error' && /^\[(bridge|worker|composer)\]/.test(m.text())) console.warn(phase, m.text().split('\n')[0]);
		});
	});
	let page = await context.newPage();
	await page.goto(url);
	await page.fill('input[autocomplete=url]', hs);
	await page.click('button:has-text("Continue")');
	await page.fill('input[autocomplete=username]', 'ana');
	await page.fill('input[autocomplete=current-password]', PASSWORD);
	await page.press('input[autocomplete=current-password]', 'Enter');
	await open(page);
	const start = performance.now();
	let sleeping = false;
	for (let i = 0; i < count; i++) {
		const elapsed = performance.now() - start;
		if (elapsed < i * period) await Bun.sleep(i * period - elapsed);
		const tick = performance.now();
		native.events.length = 0;
		const marker = String(i).padStart(8, '0');
		const sent = 'browser ' + marker;
		const incoming = 'native ' + marker;
		const offline = i % 4 === 1;
		const handoff = i % 4 === 2;
		const reload = i % 4 === 3;
		phase = `round ${i} prepare`;
		if (handoff) {
			phase = `round ${i} open follower`;
			const follower = await context.newPage();
			await follower.goto(url);
			await open(follower);
			await page.close();
			page = follower;
		}
		if (offline) await context.setOffline(true);
		phase = `round ${i} send`;
		const field = page.locator('section textarea');
		await field.fill(sent);
		await field.press('Enter');
		await page.locator('article', { hasText: sent }).waitFor();
		if (offline) {
			await Bun.sleep(2048);
			await context.setOffline(false);
		}
		if (sleeping) {
			phase = `round ${i} reopen native store`;
			await native.run('open', native.dir, native.key, true);
			await native.until('rooms', '"Soak"');
			await native.run('subscribe', topic);
			sleeping = false;
		}
		phase = `round ${i} receive on native`;
		await native.until(topic, sent, 131_072);
		if (reload) {
			await page.reload();
			await open(page);
		}
		phase = `round ${i} receive on web`;
		await native.call('send', { roomId, body: incoming });
		await page.locator('article[data-event-id]', { hasText: incoming }).waitFor();
		const messages = page.locator('article[data-event-id]').filter({ hasText: marker });
		await messages.nth(1).waitFor();
		const rows = await messages.allTextContents();
		assert.equal(rows.length, 2);
		assert(rows[0].includes(sent) && rows[1].includes(incoming));
		assert.deepEqual(errors, []);
		if (reload && i + 1 < count) {
			phase = `round ${i} background native`;
			await native.run('close');
			sleeping = true;
		}
		console.log(new Date().toISOString(), i + 1, handoff ? 'handoff' : reload ? 'reload' : offline ? 'reconnect' : 'exchange',
			Math.round(performance.now() - tick), 'ms');
	}
} catch (error) {
	console.error('Failed during', phase, errors);
	throw error;
} finally {
	native?.stop();
	await browser?.close();
	app.close();
	await removeHomeservers([name]);
	removeStores();
}
