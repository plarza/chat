// Optional Playwright test instrumentation. Collect timing and control type only.
// Never copy typed text, user names, messages, DOM paths or URLs into the results.
import type { Browser, BrowserContext } from 'playwright-core';
import { appendFileSync, mkdirSync } from 'node:fs';

export function observeInteractions(browser: Browser, suite: string): Browser {
	const filename = process.env.CHAT_INTERACTION_BENCH === 'touch' ? 'touch.jsonl' : 'interactions.jsonl';
	const out = new URL('.data/' + filename, import.meta.url);
	mkdirSync(new URL('.', out), { recursive: true });
	async function attach(context: BrowserContext) {
		await context.exposeBinding('__chatReport', (_, sample) => {
			appendFileSync(out, JSON.stringify({ suite, ...sample }) + '\n');
		});
		await context.addInitScript(() => {
			if (window !== window.top) return;
			const report = (window as Window & { __chatReport?: (sample: unknown) => Promise<void> }).__chatReport;
			for (const event of [
				'keydown',
				'input',
				'click',
				'contextmenu',
				'wheel',
				'touchstart',
				'touchend',
				'drop'
			]) {
				addEventListener(
					event,
					(e) => {
						if (!report || !e.isTrusted || document.visibilityState !== 'visible') return;
						const control =
							e.target instanceof Element
								? (e.target.closest('button, a, input, textarea, select, article, [role]')?.localName ?? 'other')
								: 'window';
						const start = e.timeStamp;
						const dispatch = performance.now() - start;
						const size = innerWidth < 768 ? 'compact' : 'wide';
						requestAnimationFrame(() => {
							const frame = performance.now() - start;
							setTimeout(() => {
								if (document.visibilityState !== 'visible') return;
								void report({ event, control, size, dispatch, frame, ms: performance.now() - start }).catch(() => {});
							}, 0);
						});
					},
					{ capture: true, passive: true }
				);
			}
		});
	}

	// Tests create additional mobile pages and clean login contexts directly.
	// Intercept their creation before the first navigation.
	return new Proxy(browser, {
		get(target, prop) {
			if (prop === 'newContext')
				return async (...args: Parameters<Browser['newContext']>) => {
					const context = await target.newContext(...args);
					await attach(context);
					return context;
				};
			if (prop === 'newPage')
				return async (...args: Parameters<Browser['newPage']>) => {
					const page = await target.newPage(...args);
					await attach(page.context());
					return page;
				};
			const value = Reflect.get(target, prop);
			return typeof value === 'function' ? value.bind(target) : value;
		}
	});
}
