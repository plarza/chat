// The benchmark: the app's production build, end to end against a real homeserver, in Chromium.
// See bench/README.md for running it.
//
//   node bench/run.ts <build dir> <label>          → bench/.data/<label>.json
//   node bench/compare.ts <label> <label>           → the table
//
// Times are taken in the page, to the frame: from navigation start, or from the click. CPU and
// memory are the browser's renderer processes (the page and the SDK's worker). "Far" is a
// visitor 300 ms away on 7 Mbit/s (Jared); "near" is 20 ms on 100 Mbit/s; the UI phases run on
// a local link, so they measure the app rather than the network. Every SDK crash (a wasm trap
// or panic in any worker) is counted, per phase.

import { chromium, type Page } from 'playwright-core';
import { execFileSync } from 'node:child_process';
import { readFileSync, writeFileSync, mkdirSync, readdirSync } from 'node:fs';
import { homedir } from 'node:os';
import { proxyHomeserver, sent, serveApp, setLink } from './serve.ts';
import { account, hs } from './matrix.ts';
import { storageProbe } from './storage-trace.ts';

const traceStorage = process.env.BENCH_IO === '1';
const stalls: [number, Record<string, number[]>][] = [];

const [buildDir, label] = process.argv.slice(2);
if (!buildDir || !label) throw new Error('usage: node bench/run.ts <build dir> <label>');
const APP = 'http://localhost:5390';
const FAR = { rtt: 300, down: 7e6 / 8 };
const NEAR = { rtt: 20, down: 100e6 / 8 };
const LOCAL = { rtt: 0, down: 0 };
const DEBUG_PORT = 9341;
const seed = JSON.parse(readFileSync(new URL('.data/seed.json', import.meta.url), 'utf8')) as {
	userId: string;
	big: string;
	rooms: { id: string; name: string; kind: string }[];
	others: string[];
};

const results: Record<string, unknown> = { label, at: new Date().toISOString() };
const note = (k: string, v: unknown) => {
	results[k] = v;
	console.log(`${k}: ${typeof v === 'number' ? Math.round(v * 10) / 10 : JSON.stringify(v)}`);
};

const appServer = await serveApp(buildDir, 5390);
const hsServer = await proxyHomeserver(hs(), 8019);

const chromePath = process.env.CHAT_CHROME || (() => {
	const base = `${homedir()}/Library/Caches/ms-playwright`;
	const dir = readdirSync(base).filter((d) => /^chromium-\d+$/.test(d)).sort().at(-1);
	return `${base}/${dir}/chrome-mac-arm64/Google Chrome for Testing.app/Contents/MacOS/Google Chrome for Testing`;
})();
const browser = await chromium.launch({ executablePath: chromePath, headless: true, args: ['--enable-precise-memory-info', `--remote-debugging-port=${DEBUG_PORT}`] });
const context = await browser.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 2, serviceWorkers: process.env.NOSW ? 'block' : 'allow' });
const cdp = await browser.newBrowserCDPSession();

await context.addInitScript(() => {
	const vitals = { lcp: undefined as number | undefined, cls: 0 };
	Object.assign(window, { __vitals: vitals });
	new PerformanceObserver((l) => {
		for (const e of l.getEntries()) vitals.lcp = e.startTime;
	}).observe({ type: 'largest-contentful-paint', buffered: true });
	let start = -Infinity, previous = -Infinity, sum = 0;
	new PerformanceObserver((l) => {
		for (const entry of l.getEntries()) {
			const e = entry as PerformanceEntry & { hadRecentInput: boolean; value: number };
			if (e.hadRecentInput) continue;
			if (e.startTime - previous >= 1000 || e.startTime - start >= 5000) {
				sum = 0;
				start = e.startTime;
			}
			previous = e.startTime;
			sum += e.value;
			vitals.cls = Math.max(vitals.cls, sum);
		}
	}).observe({ type: 'layout-shift', buffered: true });
});

// ---------------------------------------------------------------------------------------------
// Crashes: every shared worker is watched for wasm traps and Rust panics.
// ---------------------------------------------------------------------------------------------
let crashes = 0;
const watched = new Set<string>();
// An attached debugger keeps a shared worker alive after its last tab closes, and a new tab then
// joins that dying worker: detach before closing them all (see freshPage).
const sockets = new Set<WebSocket>();
const watcher = setInterval(async () => {
	try {
		const list = (await (await fetch(`http://localhost:${DEBUG_PORT}/json/list`)).json()) as { id: string; type: string; webSocketDebuggerUrl: string }[];
		for (const w of list.filter((t) => ['shared_worker', 'worker'].includes(t.type) && !watched.has(t.id))) {
			watched.add(w.id);
			const ws = new WebSocket(w.webSocketDebuggerUrl);
			sockets.add(ws);
			ws.onclose = () => sockets.delete(ws);
			ws.onopen = () => {
				ws.send(JSON.stringify({ id: 1, method: 'Runtime.enable' }));
				if (traceStorage) ws.send(JSON.stringify({ id: 2, method: 'Runtime.evaluate', params: { expression: storageProbe } }));
			};
			ws.onmessage = (ev) => {
				const m = JSON.parse(String(ev.data));
				const text = m.method === 'Runtime.consoleAPICalled' ? String(m.params.args?.[0]?.value ?? '') : m.method === 'Runtime.exceptionThrown' ? String(m.params.exceptionDetails?.exception?.description ?? '') : '';
				if (/^panicked at|RuntimeError/.test(text)) crashes++;
				if (traceStorage && text.startsWith('[storage] ')) stalls.push(JSON.parse(text.slice(10)));
			};
		}
	} catch {}
}, 250);

/** CPU seconds and resident memory of the renderers (page and worker), and the GPU process. */
async function processes() {
	const { processInfo } = (await cdp.send('SystemInfo.getProcessInfo')) as { processInfo: { type: string; id: number; cpuTime: number }[] };
	let cpu = 0;
	let rss = 0;
	for (const p of processInfo) {
		if (p.type !== 'renderer' && p.type !== 'GPU') continue;
		cpu += p.cpuTime;
		try {
			rss += Number(execFileSync('ps', ['-o', 'rss=', '-p', String(p.id)]).toString().trim()) * 1024;
		} catch {}
	}
	return { cpu, rss };
}

/** Resolves to performance.now() at the first frame `cond` holds (evaluated in the page), or NaN. */
async function until(page: Page, cond: string, timeout = 60_000): Promise<number> {
	try {
		return await page.evaluate(
			([src, ms]) =>
				new Promise<number>((resolve) => {
					const f = new Function(`return (${src})`) as () => boolean;
					const end = performance.now() + (ms as number);
					const tick = () => {
						let ok = false;
						try {
							ok = !!f();
						} catch {}
						if (ok) resolve(performance.now());
						else if (performance.now() > end) resolve(NaN);
						else requestAnimationFrame(tick);
					};
					tick();
				}),
			[cond, timeout] as const
		);
	} catch {
		return NaN;
	}
}

// A virtual list exposes its logical size. Still require painted row controls.
const ROWS = `(document.querySelector('aside :is(ul li, [data-room-key]) button.row') ? Number(document.querySelector('aside [data-room-count]')?.dataset.roomCount ?? document.querySelectorAll('aside :is(ul li, [data-room-key])').length) : 0)`;
const MESSAGES = `document.querySelectorAll('section [data-item-id]').length`;
const SIGNIN = `!!document.querySelector('input[autocomplete=url]')`;
const settle = (page: Page, ms = 1500) => page.waitForTimeout(ms);

async function phase(name: string, fn: () => Promise<void>) {
	const before = crashes;
	try {
		await fn();
	} catch (e) {
		note(`${name}.failed`, String((e as Error).message).split('\n')[0].slice(0, 120));
	}
	note(`${name}.crashes`, crashes - before);
}

/** A fresh tab after the last one closed: the worker starts over. */
async function freshPage(): Promise<Page> {
	for (const ws of sockets) ws.close();
	sockets.clear();
	for (const p of context.pages()) await p.close();
	await new Promise((r) => setTimeout(r, 1500));
	return context.newPage();
}

let page = await context.newPage();

// ---------------------------------------------------------------------------------------------
// 1. First visit, as Jared: the sign-in screen, then signing in and the first sync.
// ---------------------------------------------------------------------------------------------
// FIRST=local: the first visit on a local link too, for builds that can't sign in from afar.
const firstLink = process.env.FIRST === 'local' ? LOCAL : FAR;
await phase('firstVisit', async () => {
	setLink(firstLink);
	sent.app = sent.hs = 0;
	await page.goto(APP, { waitUntil: 'commit' });
	note('firstVisit.signInShown', await until(page, SIGNIN));
	await page.click('button:has-text("Continue")');
	await page.waitForSelector('input[autocomplete=username]', { timeout: 120_000 });
	note('firstVisit.sdkReady', await page.evaluate(() => performance.now()));
	await page.fill('input[autocomplete=username]', 'bench');
	await page.fill('input[autocomplete=current-password]', 'bench-password');
	const submit = await page.evaluate(() => {
		(document.querySelector('form button') as HTMLButtonElement).click();
		return performance.now();
	});
	note('firstVisit.signIn→rooms', (await until(page, `${ROWS} >= 20`)) - submit);
	note('firstVisit.signIn→allRooms', (await until(page, `${ROWS} >= ${seed.rooms.length}`)) - submit);
	note('firstVisit.roomsListed', await page.evaluate(ROWS));
	await settle(page, 2000);
	const metrics = await page.evaluate(() => {
		const vitals = (window as unknown as { __vitals: { lcp?: number; cls: number } }).__vitals;
		const nav = performance.getEntriesByType('navigation')[0] as PerformanceNavigationTiming;
		return { ...vitals, ttfb: nav.responseStart, fcp: performance.getEntriesByName('first-contentful-paint')[0]?.startTime };
	});
	for (const [name, value] of Object.entries(metrics)) if (value !== undefined) note(`firstVisit.${name}`, value);
	note('firstVisit.appBytes', sent.app);
	note('firstVisit.homeserverBytes', sent.hs);
});

/** Opens the big room from the list, as a person would. */
async function openBig() {
	await until(page, `${ROWS} >= 20`, 60_000);
	const current = await page.evaluate(() => document.querySelector('aside :is(ul li, [data-room-key]) button[aria-current=page]')?.textContent ?? '');
	if (!current.includes('General')) await page.click('aside :is(ul li, [data-room-key]) button:has-text("General")', { timeout: 20_000 });
	if (Number.isNaN(await until(page, `${MESSAGES} >= 10 && !!document.querySelector('aside :is(ul li, [data-room-key]) button[aria-current=page]')?.textContent?.includes('General')`)))
		throw new Error('the big room never showed its messages');
	await settle(page, 1000);
}

// A baseline whose worker died at sign-in can only come back in a new tab.
setLink(LOCAL);
page = await freshPage();
await page.goto(APP);
await phase('setup', openBig);

// ---------------------------------------------------------------------------------------------
// 2. Coming back: a new tab after the last one closed (the worker starts over). Rooms listed,
//    and the conversation you were in readable. Near, and far.
// ---------------------------------------------------------------------------------------------
for (const [name, l] of [['near', NEAR], ['far', FAR]] as const) {
	await phase(`return.${name}`, async () => {
		page = await freshPage();
		setLink(l);
		sent.app = sent.hs = 0;
		await page.goto(APP, { waitUntil: 'commit' });
		const [rows, messages] = await Promise.all([until(page, `${ROWS} >= 20`), until(page, `${MESSAGES} >= 10`)]);
		note(`return.${name}.rooms`, rows);
		note(`return.${name}.messages`, messages);
		await settle(page, 4000);
		note(`return.${name}.appBytes`, sent.app);
		note(`return.${name}.homeserverBytes`, sent.hs);
	});
}

// The rest measures the app, not the network.
setLink(LOCAL);
page = await freshPage();
await page.goto(APP);
await until(page, `${ROWS} >= 20`);
await settle(page, 3000);

// ---------------------------------------------------------------------------------------------
// 3. Switching rooms: the first 25 in the list, then back through them.
// ---------------------------------------------------------------------------------------------
async function switchTo(index: number) {
	return page.evaluate(
		(i) =>
			new Promise<{ ms: number; live: number; shell: number; long: number }>((resolve, reject) => {
				const section = () => document.querySelector('section');
				section()?.querySelectorAll('[data-item-id]').forEach((e) => e.setAttribute('data-bench-old', ''));
				const target = document.querySelectorAll<HTMLButtonElement>('aside :is(ul li, [data-room-key]) button')[i];
				if (!target) return reject(new Error(`no room ${i}`));
				if (target.getAttribute('aria-current') === 'page') return resolve({ ms: -1, live: -1, shell: -1, long: 0 });
				let long = 0;
				const po = new PerformanceObserver((l) => (long += l.getEntries().reduce((a, e) => a + e.duration, 0)));
				po.observe({ type: 'longtask' });
				const t0 = performance.now();
				const old = section();
				let shell = -1, ms = -1;
				target.click();
				const end = t0 + 20_000;
				const tick = () => {
					const s = section();
					if (shell < 0 && s && old !== s) shell = performance.now() - t0;
					const content = s?.querySelector('[data-item-id]:not([data-bench-old])') && !s.querySelector('[data-bench-old]');
					if (content && ms < 0) ms = performance.now() - t0;
					if (content && s?.querySelector('[data-timeline][data-live]')) {
						const live = performance.now() - t0;
						setTimeout(() => (po.disconnect(), resolve({ ms, live, shell, long })), Math.max(0, 500 + ms - live));
					} else if (performance.now() > end) reject(new Error('switch timed out'));
					else requestAnimationFrame(tick);
				};
				tick();
			}),
		index
	);
}
const stats = (xs: number[]) => {
	const s = [...xs].sort((a, b) => a - b);
	return { median: s[Math.floor(s.length / 2)], p95: s[Math.min(s.length - 1, Math.floor(s.length * 0.95))], max: s.at(-1)! };
};
await phase('switch', async () => {
	for (const pass of ['first', 'again']) {
		const ms: number[] = [], live: number[] = [], shell: number[] = [];
		const long: number[] = [];
		for (let i = 0; i < 25; i++) {
			const r = await switchTo(i);
			if (r.ms < 0) continue;
			ms.push(r.ms);
			live.push(r.live);
			shell.push(r.shell);
			long.push(r.long);
		}
		note(`switch.${pass}`, stats(ms));
		note(`switch.${pass}.shell`, stats(shell));
		note(`switch.${pass}.live`, stats(live));
		note(`switch.${pass}.samples`, { ms, live, shell });
		note(`switch.${pass}.longTaskMs`, long.reduce((a, b) => a + b, 0));
	}
});

// ---------------------------------------------------------------------------------------------
// 4. Scrolling back through 1,500 messages of the big room.
// ---------------------------------------------------------------------------------------------
await phase('scroll', async () => {
	await openBig();
	await page.mouse.move(800, 400);
	const t0 = await page.evaluate(() => {
		const w = window as unknown as { __frames: number[]; __long: number };
		w.__frames = [];
		w.__long = 0;
		new PerformanceObserver((l) => (w.__long += l.getEntries().reduce((a, e) => a + e.duration, 0))).observe({ type: 'longtask' });
		let last = performance.now();
		const f = (t: number) => {
			w.__frames.push(t - last);
			last = t;
			if (w.__frames.length < 100_000) requestAnimationFrame(f);
		};
		requestAnimationFrame(f);
		return performance.now();
	});
	const before = await processes();
	let loaded = 0;
	const deadline = Date.now() + 90_000;
	while (Date.now() < deadline) {
		await page.mouse.wheel(0, -1500);
		await page.waitForTimeout(60);
		// Compare equal histories even when the DOM only contains the viewport.
		loaded = await page.evaluate(() => Number(document.querySelector('section [data-timeline]')?.getAttribute('data-messages'))
			|| document.querySelectorAll('section [data-item-id], section [data-parked]').length);
		if (loaded >= 1500) break;
	}
	const t1 = await page.evaluate(() => performance.now());
	const after = await processes();
	const frames = await page.evaluate(() => (window as unknown as { __frames: number[] }).__frames.slice(1));
	await page.evaluate(() => ((window as unknown as { __frames: number[] }).__frames.length = 100_000));
	note('scroll.messages', loaded);
	note('scroll.seconds', (t1 - t0) / 1000);
	note('scroll.cpuSeconds', after.cpu - before.cpu);
	note('scroll.jankyFrames', frames.filter((f) => f > 50).length);
	note('scroll.worstFrameMs', Math.max(...frames));
	note('scroll.longTaskMs', await page.evaluate(() => (window as unknown as { __long: number }).__long));
	const ms = await page.context().newCDPSession(page);
	await ms.send('Performance.enable');
	const m = (await ms.send('Performance.getMetrics')) as { metrics: { name: string; value: number }[] };
	const metric = (n: string) => m.metrics.find((x) => x.name === n)?.value ?? 0;
	note('scroll.domNodes', metric('Nodes'));
	note('scroll.pageHeapMB', metric('JSHeapUsedSize') / 1e6);
	note('scroll.rendererMB', after.rss / 1e6);
	await ms.send('HeapProfiler.collectGarbage');
	const retained = (await ms.send('Performance.getMetrics')).metrics;
	note('scroll.mountedMessages', await page.evaluate(MESSAGES));
	note('scroll.retainedNodes', retained.find((x) => x.name === 'Nodes')?.value);
	note('scroll.retainedHeapMB', (retained.find((x) => x.name === 'JSHeapUsedSize')?.value ?? 0) / 1e6);
	if (loaded < 1500) throw new Error('History ended before 1500 messages');
	// Validate the actual rendered content separately, outside the timed run.
	// A low DOM count alone would also reward a blank viewport.
	const jumps = await page.evaluate(async (rounds) => {
		// Today's version scrolls the timeline itself; the list in the new one scrolls from its end.
		const area = document.querySelector<HTMLElement>('section [data-timeline] .aza-scroller') ?? document.querySelector<HTMLElement>('section [data-timeline]')!;
		const ids = new Set<string>();
		const counts: number[] = [];
		for (let i = 0; i < rounds * 4; i++) {
			const fraction = [0.75, 0.25, 0.5, 1][i % 4];
			area.scrollTop = (area.scrollHeight - area.clientHeight) * (area.classList.contains('aza-scroller') ? -fraction : fraction);
			for (let i = 0; i < 5; i++) await new Promise(requestAnimationFrame);
			const box = area.getBoundingClientRect();
			const center = (box.top + box.bottom) / 2;
			const row = [...area.querySelectorAll<HTMLElement>('[data-item-id]')].find((node) => {
				const r = node.getBoundingClientRect();
				return r.height > 0 && r.bottom >= center - 50 && r.top <= center + 50;
			});
			if (row) ids.add(row.dataset.itemId!);
			if (i % 4 === 3) { counts.push(ids.size); ids.clear(); }
		}
		return counts;
	}, traceStorage ? 20 : 1);
	note('scroll.distinctJumpTargets', Math.min(...jumps));
	if (traceStorage) note('scroll.jumpGroups', jumps);
	if (jumps.some((count) => count !== 4)) throw new Error('Blank or stuck viewport after a large scroll');
});

// ---------------------------------------------------------------------------------------------
// 5. Typing: input to the next frame, per key; then sending, to the message showing.
// ---------------------------------------------------------------------------------------------
await phase('typing', async () => {
	page = await freshPage();
	await page.goto(APP);
	await openBig();
	await page.click('section textarea');
	await page.evaluate(() => {
		const w = window as unknown as { __keys: number[] };
		w.__keys = [];
		addEventListener(
			'keydown',
			() => {
				const t = performance.now();
				requestAnimationFrame(() => setTimeout(() => w.__keys.push(performance.now() - t)));
			},
			true
		);
	});
	const text = `The quick brown fox jumps over the lazy dog ${Date.now()}`;
	await page.keyboard.type(text, { delay: 40 });
	note('typing.keyToFrame', stats(await page.evaluate(() => (window as unknown as { __keys: number[] }).__keys)));
	const sendMs = await page.evaluate(
		(t) =>
			new Promise<number>((resolve) => {
				const t0 = performance.now();
				const ta = document.querySelector('section textarea') as HTMLTextAreaElement;
				ta.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter', bubbles: true, cancelable: true }));
				const end = t0 + 20_000;
				const tick = () => {
					const last = [...document.querySelectorAll('section [data-item-id]')].at(-1);
					if (last?.textContent?.includes(t)) resolve(performance.now() - t0);
					else if (performance.now() > end) resolve(NaN);
					else requestAnimationFrame(tick);
				};
				tick();
			}),
		text
	);
	note('typing.sendToShown', sendMs);
});

// ---------------------------------------------------------------------------------------------
// 6. Traffic: 4 messages a second into the open room and 10 across 20 others, for 20 s.
// 7. Idle: 20 s of nothing.
// ---------------------------------------------------------------------------------------------
// Each group has different members. Sending as a random non-member used to
// silently lose most of the background traffic to 403 responses.
const senders = await Promise.all(seed.others.slice(0, 10).map((n) => account(n)));
const bench = await account('bench');
const groups = await Promise.all(seed.rooms.filter((r) => r.kind === 'group').slice(0, 20).map(async ({ id }) => {
	const { joined } = await bench.call('GET', `/_matrix/client/v3/rooms/${encodeURIComponent(id)}/joined_members`);
	return { id, sender: senders.find((s) => joined[s.userId]) ?? bench };
}));
async function traffic(seconds: number) {
	let n = 0;
	for (let second = 0; second < seconds; second++) {
		const t = Date.now();
		const jobs: Promise<unknown>[] = [];
		for (let i = 0; i < 4; i++) jobs.push(senders[n++ % senders.length].send(seed.big, { msgtype: 'm.text', body: `traffic ${n} into the open room` }));
		for (let i = 0; i < 10; i++) {
			const { sender, id } = groups[(second * 10 + i) % groups.length];
			jobs.push(sender.send(id, { msgtype: 'm.text', body: `traffic ${++n} elsewhere` }));
		}
		await Promise.all(jobs);
		await new Promise((r) => setTimeout(r, Math.max(0, 1000 - (Date.now() - t))));
	}
	note('traffic.sent', n);
}
async function measured(name: string, during: () => Promise<unknown>) {
	const s = await page.context().newCDPSession(page);
	await s.send('Performance.enable');
	const metric = async (n: string) => ((await s.send('Performance.getMetrics')) as { metrics: { name: string; value: number }[] }).metrics.find((x) => x.name === n)?.value ?? 0;
	const before = await processes();
	const busy0 = await metric('TaskDuration');
	await page.evaluate(() => {
		const w = window as unknown as { __long: number };
		w.__long = 0;
		new PerformanceObserver((l) => (w.__long += l.getEntries().reduce((a, e) => a + e.duration, 0))).observe({ type: 'longtask' });
	});
	await during();
	const after = await processes();
	note(`${name}.cpuSeconds`, after.cpu - before.cpu);
	note(`${name}.pageMainThreadSeconds`, (await metric('TaskDuration')) - busy0);
	note(`${name}.longTaskMs`, await page.evaluate(() => (window as unknown as { __long: number }).__long));
	note(`${name}.rendererMB`, after.rss / 1e6);
}
await phase('traffic', async () => {
	await openBig();
	await measured('traffic', () => traffic(20));
	await settle(page, 2000);
});
await phase('idle', async () => {
	await openBig();
	await settle(page, 3000);
	await measured('idle', () => page.waitForTimeout(20_000));
});

// ---------------------------------------------------------------------------------------------
// 8. Surfaces: click to shown, for each panel and dialog.
// ---------------------------------------------------------------------------------------------
async function surface(name: string, open: string, shown: string) {
	const before = await processes();
	const ms = await page.evaluate(
		([o, s]) =>
			new Promise<number>((resolve) => {
				const t0 = performance.now();
				(new Function(o as string) as () => void)();
				const check = new Function(`return (${s})`) as () => boolean;
				const end = t0 + 20_000;
				const tick = () => {
					let ok = false;
					try {
						ok = !!check();
					} catch {}
					if (ok) resolve(performance.now() - t0);
					else if (performance.now() > end) resolve(NaN);
					else requestAnimationFrame(tick);
				};
				tick();
			}),
		[open, shown] as const
	);
	note(`surface.${name}`, ms);
	const after = await processes();
	note(`surface.${name}.cpuMs`, 1000 * (after.cpu - before.cpu));
	note(`surface.${name}.rssMB`, after.rss / 1e6);
	await page.keyboard.press('Escape');
	await settle(page, 600);
}
await phase('surfaces', async () => {
	await openBig();
	const click = (sel: string) => `document.querySelector(${JSON.stringify(sel)}).click()`;
	const pressed = (label: string) => `document.querySelector('section [aria-label=${label}][aria-pressed=true]')?.click()`;
	await page.evaluate((js) => new Function(js)(), pressed('Members'));
	await settle(page, 400);
	await surface('members', click('section [aria-label=Members]'), `document.querySelectorAll('.pane li').length >= 10`);
	await page.evaluate((js) => new Function(js)(), pressed('Members'));
	await settle(page, 400);
	await surface('search', click('section [aria-label=Search]'), `!!document.querySelector('.pane input')`);
	await page.evaluate((js) => new Function(js)(), pressed('Search'));
	await settle(page, 400);
	// Your settings open in the sidebar, a room's as a pane beside it; each closes from its button.
	const settingsPane = `!!document.querySelector('aside.pane[aria-label=Settings] button')`;
	await surface('settings', click('button[aria-label^="Settings"]'), `!!document.querySelector('nav[aria-label="Settings sections"] button')`);
	await page.evaluate((js) => new Function(js)(), `document.querySelector('button[aria-label^="Close settings"]')?.click()`);
	await settle(page, 400);
	await surface('roomSettings', click('section [aria-label="Room settings"]'), settingsPane);
	await page.evaluate((js) => new Function(js)(), pressed('"Room settings"'));
	await settle(page, 400);
	await surface('emoji', click('section [aria-label=Emoji]'), `document.querySelectorAll('[role=dialog] button, dialog[open] button').length > 50`);
	await surface('switcher', `window.dispatchEvent(new KeyboardEvent('keydown', { key: 'k', metaKey: true, bubbles: true }))`, `document.querySelectorAll('dialog[open] li, dialog[open] [role=option], dialog[open] button').length > 5`);
});

// ---------------------------------------------------------------------------------------------
// 9. Memory, after all of it.
// ---------------------------------------------------------------------------------------------
await phase('end', async () => {
	const s = await page.context().newCDPSession(page);
	await s.send('Performance.enable');
	await s.send('HeapProfiler.collectGarbage').catch(() => {});
	const m = (await s.send('Performance.getMetrics')) as { metrics: { name: string; value: number }[] };
	const metric = (n: string) => m.metrics.find((x) => x.name === n)?.value ?? 0;
	note('end.domNodes', metric('Nodes'));
	note('end.pageHeapMB', metric('JSHeapUsedSize') / 1e6);
	note('end.rendererMB', (await processes()).rss / 1e6);
	// Which process holds it: the page, the SDK's worker, the service worker, the GPU.
	const { processInfo } = (await cdp.send('SystemInfo.getProcessInfo')) as { processInfo: { type: string; id: number }[] };
	const each: Record<string, number> = {};
	for (const p of processInfo) {
		if (p.type !== 'renderer' && p.type !== 'GPU') continue;
		try {
			const mb = Number(execFileSync('ps', ['-o', 'rss=', '-p', String(p.id)]).toString().trim()) / 1024;
			each[`${p.type}${Object.keys(each).filter((k) => k.startsWith(p.type)).length || ''}`] = Math.round(mb);
		} catch {}
	}
	note('end.processesMB', each);
});
if (traceStorage) {
	stalls.sort(([a], [b]) => b - a);
	note('storage.slowIntervals', stalls.length);
	note('storage.slowest', stalls[0]);
}
note('crashes', crashes);

mkdirSync(new URL('.data/', import.meta.url), { recursive: true });
writeFileSync(new URL(`.data/${label}.json`, import.meta.url), JSON.stringify(results, null, 2));
clearInterval(watcher);
await browser.close();
appServer.close();
hsServer.close();
// Keep the partial report for diagnosis, and make failures visible to CI.
const failed = Object.entries(results).some(([key, value]) =>
	key.endsWith('.failed') || (typeof value === 'number' && !Number.isFinite(value))
);
process.exit(crashes > 0 || failed ? 1 : 0);
