// Somebody signed in on the web app there was opens the C app: they are signed in there too, and the two don't take the account from each other in turns.
// `SITE=DIR bun web/tests/beside_old.ts`, on the built site.
import { join } from 'node:path';
import { chromium } from '../../bench/node_modules/playwright-core';
import { homeserver, PASSWORD } from '../../ios/tests/real';

const root = process.env.SITE!, all = [...new Bun.Glob('chromium-*/chrome-mac-arm64/*.app/Contents/MacOS/*').scanSync(`${process.env.HOME}/Library/Caches/ms-playwright`)].sort();
const browser = await chromium.launch({ executablePath: process.env.CHAT_CHROME ?? `${process.env.HOME}/Library/Caches/ms-playwright/${all.at(-1)}`, args: ['--enable-unsafe-webgpu', '--use-angle=metal'] });
const { url: hs, stop } = await homeserver();
let bad = 0;
const so = (is: unknown, what: string) => (console.log(`${is ? '✓' : '✗'} ${what}`), is || bad++);
const server = Bun.serve({ port: 0, async fetch(r) { const p = decodeURIComponent(new URL(r.url).pathname), f = Bun.file(join(root, p)); return new Response(p !== '/' && (await f.exists()) ? f : Bun.file(join(root, 'index.html'))); } });
try {
	const api = async (path: string, token: string, body: unknown) => (await (await fetch(`${hs}/_matrix/client/v3${path}`, { method: 'POST', headers: { authorization: `Bearer ${token}` }, body: JSON.stringify(body) })).json()) as any;
	const who = { username: 'mira', password: PASSWORD }, { session } = await api('/register', '', who), { access_token } = await api('/register', '', { ...who, auth: { type: 'm.login.registration_token', token: 'real', session } });
	await api('/createRoom', access_token, { name: 'kitchen' });
	const c = await browser.newContext({ viewport: { width: 1280, height: 820 } }), old = await c.newPage();
	let loads = 0;
	old.on('load', () => loads++);
	await old.goto(server.url.href);
	await old.fill('input[autocomplete=url]', hs), await old.getByRole('button', { name: 'Continue' }).click();
	await old.fill('input[autocomplete=username]', 'mira'), await old.fill('input[autocomplete=current-password]', PASSWORD), await old.press('input[autocomplete=current-password]', 'Enter');
	so(await old.getByText('kitchen').first().waitFor({ timeout: 24576 }).then(() => true, () => false), 'signed in on the app there was');
	const now = await c.newPage();
	let again = 0;
	now.on('load', () => again++);
	await now.goto(new URL('/new.html', server.url).href);
	const sees = async () => { for (const until = Date.now() + 16384; Date.now() < until; await Bun.sleep(64)) if (await now.evaluate(() => ((globalThis as any).touchable?.() ?? []).some((h: any) => h.name.startsWith('kitchen'))).catch(() => false)) return true; };
	so(await sees(), 'the C app has the same account, and nobody signs in again');
	const [was, is] = [loads, again];
	await Bun.sleep(6144);
	so(loads === was && again === is, 'and both stay as they are');
	so(await sees(), 'and it still shows the chats');
} finally { await Promise.race([browser.close(), Bun.sleep(4000)]); server.stop(true); await stop(); }
process.exit(bad ? 1 : 0);
