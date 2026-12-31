// Renders docs/showcase.html at 2x on a transparent background, to docs/showcase.webp (lossy).
// Needs Chrome. `bun render-showcase.ts` from bench/.
import { Chrome } from '../web/tests/chrome';

const dir = new URL('../docs/', import.meta.url).pathname;
const chrome = await Chrome.opens('--allow-file-access-from-files'), page = await (await chrome.person({ width: 1648, height: 904, sharp: 2 })).tab();
await page.goes(`file://${dir}showcase.html`);
await page.run(() => Promise.all([...document.images].map((i) => i.decode())));
await page.shot(`${dir}showcase.png`, true);
await chrome.closes();
// Lossy WebP keeps the alpha channel at a fraction of the PNG's size.
await Bun.$`cwebp -quiet -q 85 -alpha_q 100 -m 6 ${dir}showcase.png -o ${dir}showcase.webp`;
await Bun.$`rm ${dir}showcase.png`;
