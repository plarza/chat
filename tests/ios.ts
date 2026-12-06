// The iPhone app under test: a simulator of its own, the app and its UI tests built for it, and
// one UI test run with its verdict. For tests that drive the real app end to end.
import { join } from 'node:path';

const root = new URL('..', import.meta.url).pathname;
export const ios = `${root}ios`;

/** A fresh iOS 27 simulator named `name`, booted. */
export async function simulator(name: string) {
	const list = JSON.parse(await Bun.$`xcrun simctl list devices available -j`.text()) as { devices: Record<string, { name: string; udid: string }[]> };
	for (const d of Object.entries(list.devices).flatMap(([, d]) => d).filter((d) => d.name === name)) await Bun.$`xcrun simctl delete ${d.udid}`.nothrow();
	const udid = (await Bun.$`xcrun simctl create ${name} "iPhone 17 Pro"`.text()).trim();
	await Bun.$`xcrun simctl boot ${udid}`.nothrow();
	return udid;
}

/** This app's engine and Xcode project, made fresh (`cargo xtask ios --dev`). */
export async function engine() {
	if (!(await Bun.file(`${ios}/build/SvtAv1Enc.xcframework/Info.plist`).exists())) await Bun.$`scripts/svtav1.sh`.cwd(ios).quiet();
	await Bun.$`cargo xtask ios --dev`.cwd(`${root}sdk`).quiet();
}

/** The app and its UI tests, built for `sim` into `dd`. */
export async function build(dir: string, dd: string, sim: string) {
	const b = await Bun.$`xcodebuild build-for-testing -project Chat.xcodeproj -scheme Chat -destination ${`platform=iOS Simulator,id=${sim}`} ARCHS=arm64 -derivedDataPath ${dd}`.cwd(dir).quiet().nothrow();
	if (b.exitCode) throw new Error(`build failed in ${dir}:\n${b.stdout.toString().split('\n').filter((l) => l.includes('error:')).join('\n')}`);
}

/** Runs one UI test (`ChatUITests/Class/testName`) with `env`; throws with XCUITest's verdict unless it passed. */
export async function uiTest(dir: string, dd: string, sim: string, only: string, env: Record<string, string>, results: string) {
	const result = join(results, `${only.replaceAll('/', '-')}.xcresult`);
	await Bun.$`rm -rf ${result}`.nothrow();
	await Bun.$`xcodebuild test-without-building -project Chat.xcodeproj -scheme Chat -destination ${`platform=iOS Simulator,id=${sim}`} -derivedDataPath ${dd} -resultBundlePath ${result} -only-testing:${only}`
		.cwd(dir)
		.env({ ...process.env, ...Object.fromEntries(Object.entries(env).map(([k, v]) => [`TEST_RUNNER_${k}`, v])) })
		.quiet()
		.nothrow();
	const summary = JSON.parse(await Bun.$`xcrun xcresulttool get test-results summary --path ${result}`.text()) as { result: string; testFailures?: { failureText: string }[] };
	if (summary.result !== 'Passed') throw new Error(`${only}: ${summary.result}: ${(summary.testFailures ?? []).map((f) => f.failureText).join('; ')}`);
}
