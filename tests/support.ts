// What the end-to-end tests share: the app on a Vite dev server, opened in Chrome.
import { afterAll, beforeAll } from 'bun:test';
import { chromium, type Browser, type Page } from '../bench/node_modules/playwright-core';

export let browser: Browser;
export let page: Page;
/** The page later tests use, when an earlier one closed the first. */
export function setPage(p: Page) {
	page = p;
}

/**
 * Serves the app on `port` for the calling file's tests (the demo, unless `env` says otherwise).
 * `env` can be a function, for what's only known once an earlier `beforeAll` has run.
 */
export function serve(port: number, env: Record<string, string> | (() => Record<string, string>) = { VITE_DEMO: '1' }) {
	let server: Bun.Subprocess<'ignore', 'pipe', 'ignore'>;
	beforeAll(async () => {
		server = Bun.spawn(['bunx', 'vite', 'dev', '--port', String(port), '--strictPort', '--bypass-lock'], {
			cwd: new URL('..', import.meta.url).pathname,
			env: { ...process.env, ...(typeof env === 'function' ? env() : env) },
			stdout: 'pipe',
			stderr: 'ignore'
		});
		// Up once it says where; what it says after that is read and dropped.
		const lines = server.stdout.pipeThrough(new TextDecoderStream())[Symbol.asyncIterator]();
		for (let out = ''; !out.includes(`localhost:${port}`); ) {
			const next = await lines.next();
			if (next.done) throw new Error(`Vite exited: ${out}`);
			out += next.value;
		}
		void (async () => {
			while (!(await lines.next()).done);
		})();
		// Chrome where it's installed, else Playwright's own Chromium.
		browser = await chromium.launch({ channel: 'chrome' }).catch(() => chromium.launch());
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
}
