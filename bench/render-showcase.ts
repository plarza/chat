// Renders docs/showcase.html to docs/showcase.png at 2x, with its rounded corners transparent.
// Needs Chrome. `bun render-showcase.ts` from bench/.
import { chromium } from 'playwright-core';

const dir = new URL('../docs/', import.meta.url).pathname;
const browser = await chromium.launch({ channel: 'chrome' });
const page = await browser.newPage({ viewport: { width: 1680, height: 960 }, deviceScaleFactor: 2 });
await page.goto(`file://${dir}showcase.html`);
await page.waitForFunction(() => [...document.images].every((i) => i.complete && i.naturalWidth > 0));
await page.screenshot({ path: `${dir}showcase.png`, omitBackground: true });
await browser.close();
