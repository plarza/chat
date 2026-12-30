#!/usr/bin/env bun
// Measures the Swift app and the C app in one simulator, the same way, from outside (README: ../iphone-c.md).
//   measure.ts UDID [floor | settle | start | tour | rest-list | rest-chat]:APPS…      APPS is an order: "old,new,new,old"
// In a turn on that simulator (sim.sh), with both installed and signed in. What was seen goes to bench/.data/iphone-c: report.ts makes the table of it.
import { mkdirSync, writeFileSync, appendFileSync, readFileSync, existsSync, rmSync, readdirSync } from 'node:fs';
import { loadavg } from 'node:os';

const here = import.meta.dir, work = `${here}/../../ios/build/cmp`, data = `${here}/../.data/iphone-c`;
mkdirSync(data, { recursive: true });
const [udid, ...segments] = process.argv.slice(2);
const apps = { old: { id: 'network.aza.chatold', name: 'Old', dir: `${work}/old` }, new: { id: 'network.aza.chatnew', name: 'New', dir: `${work}/new` }, floor: { id: 'network.aza.chatbench.floor', name: 'Floor', dir: '' } } as const;
type App = keyof typeof apps;
const path = (a: App) => a === 'floor' ? `${work}/runner/dd/Build/Products/Debug-iphonesimulator/Floor.app` : `${apps[a].dir}/dd/Build/Products/Release-iphonesimulator/Chat.app`;
const sh = (...c: string[]) => Bun.spawnSync(c, { stdout: 'pipe', stderr: 'pipe' }).stdout.toString();
const simctl = (...c: string[]) => sh('xcrun', 'simctl', ...c);
const sleep = (s: number) => Bun.sleep(s * 1000);

// ---- the runner in the simulator
const cmd = `${work}/cmd`, said = `${cmd}.said`;
writeFileSync(cmd, ''), rmSync(said, { force: true });
const products = `${work}/runner/dd/Build/Products`;
const runner = Bun.spawn(['xcodebuild', 'test-without-building', '-xctestrun', `${products}/${readdirSync(products).find((f) => f.endsWith('.xctestrun'))}`, '-destination', `id=${udid}`, '-parallel-testing-enabled', 'NO', '-collect-test-diagnostics', 'never'],
	{ env: { ...process.env, TEST_RUNNER_CMD: cmd }, stdout: Bun.file(`${work}/runner.log`), stderr: 'ignore' });
let id = 0;
interface Said { id: number; from: number; to: number; [k: string]: unknown }
async function answer(n: number, most = 30): Promise<Said> {
	for (let i = 0; i < most * 200; i++) {
		if (existsSync(said)) for (const l of readFileSync(said, 'utf8').split('\n')) if (l.endsWith('}') && JSON.parse(l).id === n) return JSON.parse(l);
		if (runner.exitCode !== null) throw new Error(`the runner ended: ${readFileSync(`${work}/runner.log`, 'utf8').slice(-600)}`);
		await Bun.sleep(5);
	}
	throw new Error('no answer');
}
/** The process touches are for. They are the Mac's own numbers. */
let front = 0;
const facing = (what: string) => (front = +(simctl('spawn', udid, 'launchctl', 'list').split('\n').find((l) => l.includes(what))?.split(/\s/)[0] ?? 0) || 0);
async function ask(what: object) {
	appendFileSync(cmd, JSON.stringify({ id: ++id, pid: front, ...what }) + '\n');
	const a = await answer(id);
	if (a.wrong) throw new Error(`a touch failed: ${a.wrong}`);
	return a;
}
const tap = (x: number, y: number) => ask({ do: 'touch', at: [[x, y, 0], [x, y, 0.06]] });
const line = (from: [number, number], to: [number, number], s: number) =>
	ask({ do: 'touch', at: Array.from({ length: 13 }, (_, i) => [from[0] + ((to[0] - from[0]) * i) / 12, from[1] + ((to[1] - from[1]) * i) / 12, (s * i) / 12]) });
/** A slow pull that is held still before it is let go of: nothing goes on by itself. */
const pull = (x: number, y: number, to: number) => ask({ do: 'touch', at: [...Array.from({ length: 17 }, (_, i) => [x, y + ((to - y) * i) / 16, i / 32]), ...Array.from({ length: 8 }, (_, i) => [x, to, 0.5 + (i + 1) / 32])] });
/** Down the screen, let go of while it moves. Even steps: with a slow beginning, or quicker than this, most were lost on the way and nothing scrolled, in either app. */
const throwDown = () => ask({ do: 'touch', at: Array.from({ length: 9 }, (_, i) => [200, 300 + 50 * i, i / 32]) });
/** The arrow, at the same place in both: the Swift app doesn't take a swipe back while its messages still glide. */
const back = () => tap(28, 83);
const shot = (file: string) => ask({ do: 'shot', file });

// ---- what is seen, for one app from here to `stop`
const row = (i: number) => rows.first + rows.each * i;
const rows = JSON.parse(existsSync(`${data}/rows.json`) ? readFileSync(`${data}/rows.json`, 'utf8') : '{"first":330,"each":64}') as { first: number; each: number };
let n = 0;
function watch(a: App, kind: string) {
	while (existsSync(`${data}/${kind}-${a}-${n}.json`)) n++;
	const out = `${data}/${kind}-${a}-${n}`, events: object[] = [], load = [loadavg()[0]];
	const p = a === 'floor' ? { exe: 'Floor', id: 'network.aza.chatbench.floor' } : { exe: 'Chat', id: apps[a].id };
	const probe = Bun.spawn([`${work}/probe`, udid, p.exe, p.id, out], { stdout: 'ignore', stderr: 'inherit' });
	const fine = (on: boolean) => (on ? writeFileSync(`${out}.fine`, '') : rmSync(`${out}.fine`, { force: true }));
	return {
		out, fine,
		mark: (what: string, at: Said | { from: number; to: number }, more: object = {}) => events.push({ what, from: at.from, to: at.to, ...more }),
		async stop() {
			fine(false);
			await sleep(0.2);
			probe.kill('SIGTERM');
			await probe.exited;
			load.push(loadavg()[0]);
			writeFileSync(`${out}.json`, JSON.stringify({ app: a, kind, load, when: new Date().toISOString(), events }, null, 1));
			console.log(`${kind} ${a} ${n}: load ${load.map((l) => l.toFixed(0)).join(' to ')}`);
		}
	};
}
/** Nothing of ours runs, and the Home Screen is there. */
async function closed() {
	for (const a of Object.values(apps)) simctl('terminate', udid, a.id);
	facing('com.apple.SpringBoard');
	await ask({ do: 'home' }), await sleep(1);
}
async function launch(a: App): Promise<Said> {
	const from = await ask({ do: 'none' });
	front = +(simctl('launch', udid, apps[a].id).split(' ')[1] ?? 0);
	if (!front) throw new Error(`${a} doesn't start`);
	return { ...from, to: (await ask({ do: 'none' })).to };
}

const does: Record<string, (a: App) => Promise<void>> = {
	/** The system's question about notifications, answered the same in both. */
	async allow(a) {
		await closed();
		await launch(a);
		await sleep(4);
		await ask({ do: 'touch', at: [[275, 518, 0], [275, 518, 0.1]], pid: 0 });
		await sleep(3);
		await shot(`${data}/allowed-${a}.png`);
	},
	// All of its history comes in.
	async settle(a) {
		await closed();
		const w = watch(a, 'settle');
		await launch(a);
		await sleep(70);
		await shot(`${w.out}.png`);
		await w.stop();
	},
	// The first start after an install, and four more. Before each it went Home and had time to close its store, as an app that iOS ends has.
	async start(a) {
		await closed();
		simctl('install', udid, path(a));
		await sleep(2);
		const w = watch(a, 'start');
		await sleep(0.5);
		for (let i = 0; i < 5; i++) {
			const from = await ask({ do: 'none' });
			Bun.spawnSync(['xcrun', 'simctl', 'launch', udid, apps[a].id], { env: { ...process.env, SIMCTL_CHILD_DYLD_INSERT_LIBRARIES: `${work}/begin.dylib`, SIMCTL_CHILD_BEGIN_FILE: `${w.out}.begin` } });
			w.mark(i ? 'warm' : 'cold', from);
			await sleep(9);
			facing('com.apple.SpringBoard'), await ask({ do: 'home' });
			await sleep(4);
			simctl('terminate', udid, apps[a].id);
			await sleep(1);
		}
		await w.stop();
	},
	async tour(a) {
		await closed();
		const w = watch(a, 'tour');
		await sleep(0.3);
		w.mark('launch', await launch(a));
		await sleep(12);
		w.mark('after start', await ask({ do: 'none' }));
		// The same four chats twice: first and later.
		w.fine(true);
		for (const again of [false, true]) for (const i of [1, 2, 3, 4]) {
			await sleep(0.1);
			w.mark(again ? 'open again' : 'open', await tap(200, row(i)), { row: i });
			await sleep(1.4);
			await back();
			await sleep(1.1);
		}
		w.fine(false);
		// The long one: thrown back six times.
		w.mark('open long', await tap(200, row(0)));
		await sleep(2);
		for (let i = 0; i < 6; i++) {
			w.mark('throw', await throwDown());
			await sleep(1.6);
		}
		w.mark('in the long chat', await ask({ do: 'none' }));
		await back();
		await sleep(1.2);
		const from = await ask({ do: 'none' });
		for (let i = 0; i < 12; i++) {
			if (i === 6) await pull(200, 700, 700 - 6 * rows.each - 10), await sleep(2);
			await tap(200, row((i % 6) + 1));
			await sleep(0.9);
			await throwDown();
			await sleep(0.6);
			await back();
			await sleep(0.8);
		}
		w.mark('tour', { from: from.from, to: (await ask({ do: 'none' })).to });
		await ask({ do: 'home' });
		await sleep(8);
		w.mark('in the background', await ask({ do: 'none' }));
		await w.stop();
	},
	async 'rest-list'(a) { await rest(a, false); },
	async 'rest-chat'(a) { await rest(a, true); }
};
async function rest(a: App, chat: boolean) {
	await closed();
	const w = watch(a, chat ? 'rest-chat' : 'rest-list');
	await launch(a);
	await sleep(12);
	if (chat) await tap(200, row(1)), await sleep(4);
	await sleep(4);
	const from = await ask({ do: 'none' });
	await sleep(60);
	w.mark('rest', { from: from.from, to: (await ask({ do: 'none' })).to });
	await shot(`${w.out}.png`);
	await w.stop();
}

await answer(0, 90);
console.log('the runner is there');
for (const s of segments) {
	const [what, order = ''] = s.split(':');
	if (what === 'floor') {
		await closed();
		const w = watch('floor', 'floor');
		await sleep(0.3);
		w.mark('launch', await launch('floor'));
		await sleep(3);
		for (let i = 0; i < 24; i++) w.mark('touch', await tap(200, 500)), await sleep(0.5);
		await w.stop();
		const box = simctl('get_app_container', udid, 'network.aza.chatbench.floor', 'data').trim();
		writeFileSync(`${w.out}.touches`, readFileSync(`${box}/Documents/touches`)), rmSync(`${box}/Documents/touches`);
		simctl('terminate', udid, 'network.aza.chatbench.floor');
	} else for (const a of order.split(',') as App[]) await does[what](a);
}
appendFileSync(cmd, '{"id":-1,"do":"end"}\n');
await Promise.race([runner.exited, sleep(12)]);
runner.kill();
