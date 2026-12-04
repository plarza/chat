// The tour, end to end: every screen of the iPhone app and the web app, in every state the tour's
// world puts it in (tests/tour/world.ts), signed in to matrix.aza.network's homeserver (vmhs, run on
// azalab-1). At each stop it proves the stop shows what it's for, runs the layout checks and (on
// the iPhone) the system's accessibility audit, and saves a screenshot. Sibling screens are held to
// each other's measures.
//
//   bun test tests/tour.test.ts        (needs ssh to azalab-1, Xcode with an iOS 27 simulator, and Chrome)
//
// Then `bun tests/tour/critic.ts` has a reviewer that didn't build it look at every screenshot,
// and tests/.tour/index.html is the contact sheet: every stop, light and dark, with what was found.
//
//   TOUR_SEEDED=1     use the world seeded last time (saved on azalab-1) instead of seeding again
//   TOUR_ONLY=<names> only the stops whose names contain one of these (comma-separated)
//   TOUR_SKIP=ios|web leave one platform out
//   TOUR_SIM=<udid>   one simulator for every pass (default: "Chat Tests", "Chat Tests 2" and "Chat Tests 3",
//                     made if they aren't there, a pass each)

import { afterAll, beforeAll, expect, test } from 'bun:test';
import { appendFileSync, existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { chromium } from '../bench/node_modules/playwright-core';
import { copyWorld, seedWorld, stopWorlds } from './tour/world.ts';
import { contactSheet, problems, type Critique, type Report } from './tour/sheet.ts';
import { webTour } from './tour/web.ts';
import { checkSent } from './tour/sent.ts';

const root = new URL('..', import.meta.url).pathname;
const out = `${root}tests/.tour`;
const reports: { name: string; report: Report }[] = [];

beforeAll(async () => {
	mkdirSync(out, { recursive: true });
	if (!process.env.TOUR_SEEDED) await seedWorld();
}, 600_000);

afterAll(async () => {
	await stopWorlds();
	const critiques: Critique[] = existsSync(`${out}/critiques.json`) ? JSON.parse(readFileSync(`${out}/critiques.json`, 'utf8')) : [];
	contactSheet(out, reports, critiques);
	console.log(`contact sheet: ${out}/index.html`);
});

/** A booted iOS 27 simulator named `name`, made if there isn't one. */
async function simulator(name: string): Promise<string> {
	const list = JSON.parse(await Bun.$`xcrun simctl list devices available -j`.text()) as { devices: Record<string, { name: string; udid: string; state: string }[]> };
	const found = Object.entries(list.devices).filter(([rt]) => rt.includes('iOS-27')).flatMap(([, d]) => d).find((d) => d.name === name);
	const udid = found?.udid ?? (await Bun.$`xcrun simctl create ${name} "iPhone 17 Pro"`.text()).trim();
	if (found?.state !== 'Booted') await Bun.$`xcrun simctl boot ${udid}`.nothrow();
	return udid;
}

// The iPhone and the web at once: the tour takes as long as the slower of the two, not both.
test.concurrent.skipIf(process.env.TOUR_SKIP === 'ios')('the iPhone app, every screen', async () => {
	// A simulator a pass (light, the largest text, dark), all at once.
	const sims = process.env.TOUR_SIM ? [process.env.TOUR_SIM] : await Promise.all(['Chat Tests', 'Chat Tests 2', 'Chat Tests 3'].map(simulator));
	const passServers: { hs: string; label: string }[] = [];
	const shares = sims.length > 1 ? [['light'], ['light-xxxl'], ['dark']] : [['light', 'dark', 'light-xxxl']];
	const dir = `${out}/ios`;
	// A run of some stops (TOUR_ONLY) replaces theirs in the last full run's report; a full run starts clean.
	const before: Report | undefined = process.env.TOUR_ONLY && existsSync(`${dir}/report.json`) ? JSON.parse(readFileSync(`${dir}/report.json`, 'utf8')) : undefined;
	if (!before) rmSync(dir, { recursive: true, force: true });
	mkdirSync(dir, { recursive: true });
	for (const i of sims.keys()) rmSync(`${dir}/report-${i}.json`, { force: true });
	const ios = `${root}ios`;
	// The AV1 encoder the app links, built once (a few minutes).
	if (!existsSync(`${ios}/build/SvtAv1Enc.xcframework`)) await Bun.$`scripts/svtav1.sh`.cwd(ios).quiet();
	await Bun.$`xcodegen generate`.cwd(ios).quiet();
	const build = await Bun.$`xcodebuild build-for-testing -project Chat.xcodeproj -scheme Chat -destination ${`platform=iOS Simulator,id=${sims[0]}`} ARCHS=arm64 -derivedDataPath build/dd`.cwd(ios).quiet().nothrow();
	if (build.exitCode) throw new Error(`build failed:\n${build.stdout.toString().split('\n').filter((l) => l.includes('error:')).join('\n')}`);
	await Promise.all(
		sims.map(async (sim, i) => {
			const servers = await Promise.all(shares[i].map(() => copyWorld()));
			passServers.push(...servers.map((hs, j) => ({ hs, label: shares[i][j] })));
			const env = { ...process.env, TEST_RUNNER_TOUR_FIXTURE: `${root}tests/tour/fixtures/photo.jpg`, TEST_RUNNER_TOUR_VIDEO: `${root}tests/tour/fixtures/video.mov`, TEST_RUNNER_TOUR_HS: servers.join(' '), TEST_RUNNER_TOUR_PASSES: shares[i].join(' '), TEST_RUNNER_TOUR_OUT: dir, TEST_RUNNER_TOUR_REPORT: `report-${i}.json`, ...(process.env.TOUR_ONLY ? { TEST_RUNNER_TOUR_ONLY: process.env.TOUR_ONLY } : {}) };
			rmSync(`${out}/ios-${i}.xcresult`, { recursive: true, force: true });
			await Bun.$`xcodebuild test-without-building -project Chat.xcodeproj -scheme Chat -destination ${`platform=iOS Simulator,id=${sim}`} -derivedDataPath build/dd -resultBundlePath ${out}/ios-${i}.xcresult`.cwd(ios).env(env).quiet().nothrow();
		})
	);
	const parts: Report[] = sims.map((_, i) => (existsSync(`${dir}/report-${i}.json`) ? JSON.parse(readFileSync(`${dir}/report-${i}.json`, 'utf8')) : { entries: [], failures: [`report-${i}: the pass never finished`] }));
	// XCUITest's own verdict too: a pass it stopped partway wrote a report with nothing wrong in it.
	for (const [i] of sims.entries()) {
		const summary = JSON.parse(await Bun.$`xcrun xcresulttool get test-results summary --path ${out}/ios-${i}.xcresult`.text()) as { result: string; testFailures?: { failureText: string }[] };
		if (summary.result !== 'Passed') parts[i].failures.push(...(summary.testFailures ?? [{ failureText: summary.result }]).map((f) => `XCUITest stopped the pass: ${f.failureText.split('\n')[0]}`));
	}
	const fresh: Report = { entries: parts.flatMap((p) => p.entries), failures: parts.flatMap((p) => p.failures) };
	const redone = new Set(fresh.entries.map((e) => `${e.name}|${e.theme}`));
	const report: Report = before
		? { entries: [...before.entries.filter((e) => !redone.has(`${e.name}|${e.theme}`)), ...fresh.entries], failures: [...before.failures.filter((f) => !fresh.entries.some((e) => f.startsWith(`${e.name}-${e.theme}:`))), ...fresh.failures] }
		: fresh;
	writeFileSync(`${dir}/report.json`, JSON.stringify(report, null, 2));
	// What the photo stops sent, as the server has it.
	for (const { hs, label } of passServers) report.failures.push(...(await checkSent(hs, label, 'iphone')));
	writeFileSync(`${dir}/report.json`, JSON.stringify(report, null, 2));
	reports.push({ name: 'ios', report });
	expect(problems('ios', report)).toEqual([]);
}, 3_600_000);

test.concurrent.skipIf(process.env.TOUR_SKIP === 'web')('the web app, every screen', async () => {
	const port = 5401;
	const server = Bun.spawn(['bunx', 'vite', 'dev', '--port', String(port), '--strictPort', '--bypass-lock'], { cwd: root, env: process.env, stdout: 'pipe', stderr: 'pipe' });
	mkdirSync(out, { recursive: true });
	writeFileSync(`${out}/vite.log`, '');
	void (async () => { for await (const t of server.stderr.pipeThrough(new TextDecoderStream())) appendFileSync(`${out}/vite.log`, t); })();
	const lines = server.stdout.pipeThrough(new TextDecoderStream())[Symbol.asyncIterator]();
	for (let s = ''; !s.includes(`localhost:${port}`); ) {
		const next = await lines.next();
		if (next.done) throw new Error(`Vite exited: ${s}`);
		s += next.value;
	}
	// Vite's own account of a page it couldn't serve (a 500 shows only its title in a screenshot).
	void (async () => { for (let n = await lines.next(); !n.done; n = await lines.next()) appendFileSync(`${out}/vite.log`, n.value); })();
	const browser = await chromium.launch({ channel: 'chrome' }).catch(() => chromium.launch());
	try {
		// A run of some stops (TOUR_ONLY) replaces theirs in the last full run's report, and leaves the
		// other stops' screenshots where they are; a full run starts clean. As the iPhone's.
		const before: Report | undefined = process.env.TOUR_ONLY && existsSync(`${out}/web/report.json`) ? JSON.parse(readFileSync(`${out}/web/report.json`, 'utf8')) : undefined;
		if (!before) rmSync(`${out}/web`, { recursive: true, force: true });
		const made: { hs: string; label: string }[] = [];
		const fresh = await webTour(browser, `http://localhost:${port}/`, async (label) => {
			const hs = await copyWorld();
			made.push({ hs, label });
			return hs;
		}, out);
		for (const { hs, label } of made) fresh.failures.push(...(await checkSent(hs, label.replace(/^web /, ''), 'web')));
		const redone = new Set(fresh.entries.map((e) => `${e.name}|${e.theme}`));
		const report: Report = before
			? { entries: [...before.entries.filter((e) => !redone.has(`${e.name}|${e.theme}`)), ...fresh.entries], failures: [...before.failures.filter((f) => !fresh.entries.some((e) => f.startsWith(`${e.name}-${e.theme}:`))), ...fresh.failures] }
			: fresh;
		writeFileSync(`${out}/web/report.json`, JSON.stringify(report, null, 2));
		reports.push({ name: 'web', report });
		expect(problems('web', report)).toEqual([]);
	} finally {
		server.kill();
		await Promise.race([browser.close(), Bun.sleep(4000)]);
	}
}, 1_800_000);
