// Production build, disposable local vmhs clone. Do not include cold setup or forced GC.
import { chromium } from 'playwright-core';
import { execFileSync } from 'node:child_process';
import { homedir } from 'node:os';
import { mkdirSync, writeFileSync, readdirSync } from 'node:fs';
import { proxyHomeserver, serveApp } from './serve.ts';
import { hs, PASSWORD } from './matrix.ts';
mkdirSync(new URL('.data/', import.meta.url), { recursive: true });
const [dir, label] = process.argv.slice(2);
const control = dir === '--blank';
if (!control && (!dir || !label || !/^[a-zA-Z0-9_-]+$/.test(label) || !/^http:\/\/localhost:\d+$/.test(hs())))
	throw Error('Supply build, label and a disposable loopback BENCH_HS');
const app = control ? null : await serveApp(dir, 5390);
const proxy = control ? null : await proxyHomeserver(hs(), 8019);
const chromePath = (() => {
	const base = `${homedir()}/Library/Caches/ms-playwright`;
	const dir = readdirSync(base)
		.filter((d) => /^chromium-\d+$/.test(d))
		.sort((a, b) => Number(a.slice(9)) - Number(b.slice(9)))
		.at(-1);
	if (!dir) throw Error('Install Playwright Chromium first');
	return `${base}/${dir}/chrome-mac-arm64/Google Chrome for Testing.app/Contents/MacOS/Google Chrome for Testing`;
})();
const browser = await chromium.launch({ executablePath: chromePath, headless: true });
try {
	const cdp = await browser.newBrowserCDPSession();
	const page = await browser.newPage({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 2 });
	const rows: { s: number; mb: number; cpu: number; gpuMB: number; renderers: number }[] = [];
	const previous = new Map<number, number>();
	const start = performance.now();
	let cpu = 0;
	async function sample() {
		const { processInfo } = await cdp.send('SystemInfo.getProcessInfo');
		const ps = processInfo.filter((p) => ['renderer', 'GPU'].includes(p.type));
		for (const p of ps) {
			cpu += Math.max(0, p.cpuTime - (previous.get(p.id) ?? (rows.length ? 0 : p.cpuTime)));
			previous.set(p.id, p.cpuTime);
		}
		const output = execFileSync('ps', ['-o', 'pid=,rss=', '-p', ps.map((p) => p.id).join(',')], {
			encoding: 'utf8'
		});
		let mb = 0,
			gpuMB = 0;
		for (const line of output.trim().split('\n')) {
			const [pid, kb] = line.trim().split(/\s+/).map(Number);
			const value = (kb * 1024) / 1e6;
			mb += value;
			if (ps.some((p) => p.type === 'GPU' && p.id === pid)) gpuMB += value;
		}
		rows.push({
			s: (performance.now() - start) / 1000,
			mb,
			cpu,
			gpuMB,
			renderers: ps.filter((p) => p.type === 'renderer').length
		});
	}
	function summarize() {
		const seconds = rows.at(-1)!.s - rows[0].s;
		const mean = (key: 'mb' | 'gpuMB') =>
			rows.slice(1).reduce((sum, r, i) => sum + ((r.s - rows[i].s) * (r[key] + rows[i][key])) / 2, 0) / seconds;
		return {
			seconds,
			meanMB: mean('mb'),
			meanGpuMB: mean('gpuMB'),
			cpuSeconds: cpu,
			meanCPUPercent: (cpu * 100) / seconds
		};
	}
	if (control) {
		await page.goto('about:blank');
		for (let i = 0; i < 24; ++i) {
			await sample();
			await page.waitForTimeout(500);
		}
		await sample();
		const metrics = summarize();
		console.log(metrics);
		writeFileSync(new URL('.data/blank.json', import.meta.url), JSON.stringify({ metrics, rows }, null, 2));
	} else {
		const failures: string[] = [];
		page.on('pageerror', (e) => failures.push(e.name));
		page.setDefaultTimeout(15000);
		await page.goto('http://localhost:5390');
		await page.click('button:has-text("Continue")');
		await page.fill('input[autocomplete=username]', 'bench');
		await page.fill('input[autocomplete=current-password]', PASSWORD);
		await page.press('input[autocomplete=current-password]', 'Enter');
		const rooms = page.locator('aside [data-room-key] button.row');
		await rooms.nth(24).waitFor();
		const general = rooms.filter({ hasText: 'General' }).first();
		await general.click();
		await page.locator('section [data-live] article').first().waitFor();
		console.log('warming up');
		await page.waitForTimeout(30000);
		await page.evaluate(() => {
			const w = window as Window & {
				daily?: { action: string; events: [string, string, number][]; first: number };
			};
			const data = (w.daily = { action: 'start', first: 0, events: [] as [string, string, number][] });
			for (const name of ['click', 'input', 'keydown', 'wheel', 'contextmenu']) {
				window.addEventListener(
					name,
					(e) => {
						const action = data.action;
						const t = e.timeStamp;
						data.first ||= t;
						requestAnimationFrame(() =>
							setTimeout(() => data.events.push([action, name, performance.now() - t]), 0)
						);
					},
					{ capture: true, passive: true }
				);
			}
		});
		await sample();
		let sampling = Promise.resolve();
		const timer = setInterval(() => {
			sampling = sampling.then(sample);
		}, 500);
		const latency: Record<string, number> = {};
		async function action(name: string, run: () => Promise<unknown>, until?: string) {
			await page.evaluate((n) => {
				const data = (window as any).daily;
				data.action = n;
				data.first = 0;
			}, name);
			await run();
			if (until) {
				await page.waitForFunction((s) => !!document.querySelector(s), until);
				latency[name] = await page.evaluate(() => performance.now() - (window as any).daily.first);
			}
			await page.waitForTimeout(900);
		}
		console.log('reading');
		await page.waitForTimeout(6000);
		for (const [i, index] of [1, 2, 4, 3, 1, 2].entries()) {
			await action('room' + i, () => rooms.nth(index).click(), 'section article[data-event-id]');
		}
		await action('general', () => general.click(), 'section [data-live] article');
		await page.mouse.move(720, 420);
		await action('scroll', async () => {
			for (let i = 0; i < 12; i++) {
				await page.mouse.wheel(0, i < 6 ? -600 : 600);
				await page.waitForTimeout(160);
			}
		});
		const message = 'Lunch by the river today?';
		await action('compose', async () => {
			await page.click('section textarea');
			await page.keyboard.type(message, { delay: 95 });
		});
		await action('send', async () => {
			await page.keyboard.press('Enter');
			await page.locator('section article').filter({ hasText: message }).last().waitFor();
			latency.sendEcho = await page.evaluate(() => performance.now() - (window as any).daily.first);
		});
		const toolbar = (name: string) => page.locator('section header [aria-label="' + name + '"]').first();
		if ((await toolbar('Members').getAttribute('aria-pressed')) === 'true')
			await action('hideMembers', () => toolbar('Members').click());
		await action('members', () => toolbar('Members').click(), '.pane li');
		await action('search', () => toolbar('Search').click(), 'aside[aria-label="Search"] input');
		await action(
			'query',
			async () => {
				await page.fill('aside[aria-label="Search"] input', 'spacing to people');
				await page.press('aside[aria-label="Search"] input', 'Enter');
			},
			'aside[aria-label="Search"] mark'
		);
		await action('closeSearch', () => toolbar('Search').click());
		await action(
			'emoji',
			() => page.click('section [aria-label="Emoji"]'),
			'[role=dialog] button,dialog[open] button'
		);
		await action('dismiss', () => page.keyboard.press('Escape'));
		await action(
			'roomSettings',
			() => toolbar('Room settings').click(),
			'aside.pane[aria-label="Settings"] button'
		);
		await action('closeSettings', () => toolbar('Room settings').click());
		await action(
			'account',
			() => page.click('button[aria-label^="Settings"]'),
			'nav[aria-label="Settings sections"] button'
		);
		await action('closeAccount', () => page.click('button[aria-label^="Close settings"]'));
		await action('switcher', () => page.keyboard.press('Meta+k'), 'dialog[open] [role=option]');
		await action('closeSwitcher', () => page.keyboard.press('Escape'));
		await page.waitForTimeout(14000);
		clearInterval(timer);
		await sampling;
		await sample();
		const events = await page.evaluate(() => (window as any).daily.events);
		const metrics = summarize();
		const list = page.locator('aside [data-room-count]');
		const mounted = await rooms.count();
		const total = (await list.count()) ? Number(await list.getAttribute('data-room-count')) : mounted;
		console.log(metrics, latency, failures, { mounted, total });
		// Verify the entire list after the sampling interval, including unmounted rows.
		if (total > mounted) {
			await list.evaluate((el) => (el.scrollTop = el.scrollHeight));
			await page.waitForFunction(
				(n) =>
					[...document.querySelectorAll('aside [aria-posinset]')].some(
						(el) => Number(el.getAttribute('aria-posinset')) === n
					),
				total
			);
			await rooms.last().click();
			await page.locator('aside [aria-current=page]').last().waitFor();
			await page.keyboard.press('Alt+ArrowUp');
			await page.waitForFunction(
				(n) => document.querySelector('aside [aria-posinset="' + (n - 1) + '"] [aria-current=page]') !== null,
				total
			);
		}
		if (failures.length) throw Error('page errors');
		writeFileSync(
			new URL('.data/' + label + '.json', import.meta.url),
			JSON.stringify({ metrics, latency, events, rows, mounted, total }, null, 2)
		);
	}
} finally {
	await browser.close();
	app?.close();
	proxy?.close();
}

// Node keeps a pool of sockets open for the long poll after the browser exits.
process.exit(0);
