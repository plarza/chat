// The tabs use one engine. Each form must submit only to the server it displays.
import { afterAll, expect, test } from 'bun:test';
import type { Page } from '../bench/node_modules/playwright-core';
import { browser, serve } from './support';

function server(oauth = false) {
	let logins = 0;
	const http = Bun.serve({
		hostname: '127.0.0.1', port: 0,
		fetch(req) {
			const { origin, pathname } = new URL(req.url);
			const headers = { 'Access-Control-Allow-Origin': '*', 'Access-Control-Allow-Headers': 'Content-Type', 'Access-Control-Allow-Methods': 'GET, POST, OPTIONS' };
			const reply = (data: unknown, status = 200) => Response.json(data, { status, headers });
			if (req.method === 'OPTIONS') return reply({});
			if (pathname.endsWith('/versions')) return reply({ versions: ['v1.12'], unstable_features: { 'org.matrix.simplified_msc3575': true } });
			if (pathname.endsWith('/login')) {
				if (req.method === 'GET') return reply({ flows: [{ type: 'm.login.password' }] });
				logins++;
				return reply({ errcode: 'M_FORBIDDEN', error: 'Fixture rejected sign-in' }, 403);
			}
			if (oauth && pathname.endsWith('/auth_metadata')) return reply({
				authorization_endpoint: origin + '/authorize', registration_endpoint: origin + '/register', token_endpoint: origin + '/token'
			});
			if (oauth && pathname === '/register') return reply({ client_id: 'chat' });
			return reply({}, 404);
		}
	});
	return { url: http.url.origin, stop: () => http.stop(true), attempts: () => logins };
}

const first = server(), second = server(), provider = server(true);
const app = serve({ VITE_HOMESERVER: first.url });
afterAll(() => { first.stop(); second.stop(); provider.stop(); });

async function select(p: Page, url: string) {
	await p.goto(app);
	await p.fill('input[autocomplete=url]', url);
	await p.getByRole('button', { name: 'Continue' }).click();
}

test('a second tab choosing a different server invalidates the old password form', async () => {
	const context = await browser.newContext();
	try {
		const a = await context.newPage();
		await select(a, first.url);
		await a.fill('input[autocomplete=username]', 'tester');
		await a.fill('input[autocomplete=current-password]', 'dummy');
		const b = await context.newPage();
		await select(b, second.url);
		await b.locator('input[autocomplete=username]').waitFor();
		await a.press('input[autocomplete=current-password]', 'Enter');
		await a.getByRole('alert').waitFor();
		expect(second.attempts()).toBe(0);
		expect(first.attempts()).toBe(0);
		await a.locator('input[autocomplete=url]').waitFor();
		await b.fill('input[autocomplete=username]', 'other');
		await b.fill('input[autocomplete=current-password]', 'dummy');
		await b.press('input[autocomplete=current-password]', 'Enter');
		await b.getByRole('alert').waitFor();
		expect(second.attempts()).toBe(1);
	} finally { await context.close(); }
}, 65_536);

test('a blocked sign-in can be retried and is discarded when the server changes', async () => {
	const p = await browser.newPage();
	try {
		await p.addInitScript(() => { window.open = () => null; });
		await select(p, provider.url);
		const retry = p.getByRole('button', { name: 'Open sign-in window' });
		await retry.click();
		expect(await retry.isVisible()).toBe(true);
		await p.fill('input[autocomplete=url]', first.url);
		expect(await retry.isVisible()).toBe(false);
	} finally { await p.close(); }
}, 65_536);

for (const mode of ['constructor', 'load', 'absent'] as const) {
	test(`sign-in works with one engine when the shared worker fails at ${mode}`, async () => {
		const context = await browser.newContext();
		try {
			await context.addInitScript((mode) => {
				class Blocked extends EventTarget {
					port = new MessageChannel().port1;
					constructor() {
						super();
						if (mode === 'constructor') throw new DOMException('Blocked', 'SecurityError');
						queueMicrotask(() => this.dispatchEvent(new Event('error')));
					}
				}
				Object.defineProperty(window, 'SharedWorker', { value: mode === 'absent' ? undefined : Blocked });
			}, mode);
			const a = await context.newPage();
			await a.goto(app);
			await a.locator('input[autocomplete=url]').waitFor({ timeout: 8192 });
			const b = await context.newPage();
			await b.goto(app);
			await b.getByText('Open in another tab').waitFor({ timeout: 8192 });
		} finally { await context.close(); }
	}, 32_768);
}

test('an unrelated callback leaves the current sign-in window active', async () => {
	const p = await browser.newPage();
	try {
		const popup = p.waitForEvent('popup');
		await select(p, provider.url);
		const w = await popup;
		const cancel = p.getByRole('button', { name: 'Cancel' });
		await cancel.waitFor();
		await p.evaluate(async () => {
			const channel = new BroadcastChannel('chat-oauth');
			channel.postMessage({ url: location.origin + '/oauth/callback?state=old&code=expired' });
			channel.close();
			await new Promise((done) => requestAnimationFrame(() => requestAnimationFrame(done)));
		});
		await cancel.click({ timeout: 4096 });
		await p.getByRole('button', { name: 'Continue' }).waitFor();
		expect(await p.getByRole('alert').count()).toBe(0);
		expect(w.isClosed()).toBe(true);
	} finally { await p.close(); }
}, 32_768);
