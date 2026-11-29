// Renders docs/showcase.html at 2x on a transparent background, to docs/showcase.webp (lossy).
// Needs Chrome. `bun render-showcase.ts` from bench/.
import { chromium } from 'playwright-core';

const dir = new URL('../docs/', import.meta.url).pathname;
const browser = await chromium.launch({ channel: 'chrome' });
const page = await browser.newPage({ viewport: { width: 1648, height: 904 }, deviceScaleFactor: 2 });
await page.goto(`file://${dir}showcase.html`);
await page.waitForFunction(() => [...document.images].every((i) => i.complete && i.naturalWidth > 0));
await page.screenshot({ path: `${dir}showcase.png`, omitBackground: true });
await browser.close();
// Lossy WebP keeps the alpha channel at a fraction of the PNG's size.
await Bun.$`cwebp -quiet -q 85 -alpha_q 100 -m 6 ${dir}showcase.png -o ${dir}showcase.webp`;
await Bun.$`rm ${dir}showcase.png`;
