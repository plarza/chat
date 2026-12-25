// What the end-to-end tests share: the app on a Vite dev server, opened in Chrome.
import { afterAll, beforeAll } from 'bun:test';
import { freePort } from './homeserver';
import { chromium, type Browser, type Page } from '../bench/node_modules/playwright-core';

export let browser: Browser;
export let page: Page;
/** The page later tests use, when an earlier one closed the first. */
export function setPage(p: Page) {
	page = p;
}

/** Chrome where it's installed (or at `CHAT_CHROME`), else Playwright's own Chromium. */
export const launch = () => (process.env.CHAT_CHROME ? chromium.launch({ executablePath: process.env.CHAT_CHROME }) : chromium.launch({ channel: 'chrome' }).catch(() => chromium.launch()));

/** The app in `dir` on a dev server of its own. */
export async function dev(dir: string, port: number, env: Record<string, string>) {
	const url = `http://localhost:${port}/`;
	const server = Bun.spawn(['node', 'node_modules/.bin/vite', 'dev', '--port', String(port), '--strictPort', '--bypass-lock'], {
		cwd: dir,
		env: { ...process.env, ...env },
		stdout: 'pipe',
		stderr: 'inherit'
	});
	// Up once it says where; what it says after that is read and dropped.
	const lines = server.stdout.pipeThrough(new TextDecoderStream())[Symbol.asyncIterator]();
	for (let out = ''; !out.includes(url); ) {
		const next = await lines.next();
		if (next.done) throw new Error(`Vite exited: ${out}`);
		out += next.value;
	}
	void (async () => {
		while (!(await lines.next()).done);
	})();
	return server;
}

/**
 * Serve this file's app at its own URL. By default it opens the demo.
 * `env` can be a function, for what's only known once an earlier `beforeAll` has run.
 */
export function serve(env: Record<string, string> | (() => Record<string, string>) = { VITE_DEMO: '1' }) {
	const suite = process.env.CHAT_INTERACTION_BENCH
		? new Error().stack?.match(/([\w-]+)\.test\.ts/)?.[1] ?? 'unknown'
		: undefined;
	const port = freePort();
	const url = `http://localhost:${port}/`;
	let server: Awaited<ReturnType<typeof dev>>;
	beforeAll(async () => {
		server = await dev(new URL('..', import.meta.url).pathname, port, typeof env === 'function' ? env() : env);
		browser = await launch();
		if (suite) {
			const { observeInteractions } = await import('../bench/interaction-probe');
			browser = observeInteractions(browser, suite);
		}
		const context = await browser.newContext({ viewport: { width: 1280, height: 820 } });
		// What the app throws, in the test's output: a failure says why.
		context.on('weberror', (e) => console.error(`[page] ${e.error().stack ?? e.error().message}`));
		page = await context.newPage();
	}, 90_000);
	// The browser can take a while to close: the server goes regardless, and the wait is bounded.
	afterAll(async () => {
		server?.kill();
		await Promise.race([browser?.close(), Bun.sleep(4000)]);
	}, 10_000);
	return url;
}
