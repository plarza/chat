// The C app in Chrome on a real homeserver with real encryption: one person's screen used with a mouse and a keyboard, and what came of it looked for on the other's.
// `bun web/tests/real.ts [PICTURES]`, after web/make.sh. The homeserver is a throwaway one (ios/tests/real.ts).
import { join } from 'node:path';
import { chromium, type Page } from '../../bench/node_modules/playwright-core';
import { homeserver, PASSWORD } from '../../ios/tests/real';

// SITE=DIR: the built site, as it is served, instead of web/build/page.
const site = process.env.SITE, root = site ?? join(import.meta.dir, '../build/page'), first = '/', keep = process.argv[2];
let bad = 0, shots = 0;
const began = Date.now(), so = (is: unknown, what: string) => (console.log(`${is ? '✓' : '✗'} ${what}  ${((Date.now() - began) / 1000).toFixed(1)} s`), is || bad++, !!is);
const newest = async () => { const all = [...new Bun.Glob('chromium-*/chrome-mac-arm64/*.app/Contents/MacOS/*').scanSync(`${process.env.HOME}/Library/Caches/ms-playwright`)].sort(); return `${process.env.HOME}/Library/Caches/ms-playwright/${all.at(-1)}`; };
const browser = await chromium.launch({ executablePath: process.env.CHAT_CHROME ?? (await newest()), headless: true, args: ['--enable-unsafe-webgpu', '--use-angle=metal', '--use-fake-device-for-media-stream', '--use-fake-ui-for-media-stream'] });
const { url: hs, stop } = await homeserver();
const api = async (method: string, path: string, token = '', body?: unknown) => (await (await fetch(`${hs}/_matrix/client/v3${path}`, { method, headers: { authorization: `Bearer ${token}` }, body: body ? JSON.stringify(body) : undefined })).json()) as any;
const register = async (user: string) => {
	const all = { username: user, password: PASSWORD, initial_device_display_name: 'by hand' }, { session } = await api('POST', '/register', '', all);
	return (await api('POST', '/register', '', { ...all, auth: { type: 'm.login.registration_token', token: 'real', session } })).access_token as string;
};
const page_ = Bun.serve({ port: 0, async fetch(r) { const p = new URL(r.url).pathname, f = Bun.file(join(root, p === '/' ? 'index.html' : decodeURIComponent(p))); return (await f.exists()) ? new Response(f) : new Response('', { status: 404 }); } });

type Hot = { name: string; x: number; y: number; w: number; h: number };
class Screen {
	constructor(readonly p: Page, readonly who: string) {
		p.on('console', (m) => { if (!/404|DevTools/.test(m.text())) console.log(`  [${who}]`, m.text().slice(0, 300)); });
		p.on('pageerror', (e) => console.log(`  [${who}] threw`, (e.stack ?? e.message).slice(0, 600)));
	}
	hots = () => this.p.evaluate(() => ((globalThis as any).touchable?.() ?? []).filter((h: any) => h.what !== 9190)) as Promise<Hot[]>;   // but headings
	/** `from`: that far right at least: 320 is past the list of chats. */
	async sees(what: string | RegExp, ms = 8192, from = 0): Promise<Hot | undefined> {
		for (const until = Date.now() + ms; ; await Bun.sleep(32)) {
			const h = (await this.hots()).find((h) => (typeof what === 'string' ? h.name.includes(what) : what.test(h.name)) && h.x >= from);
			if (h || Date.now() > until) return h;
		}
	}
	async click(what: string | RegExp, how: { button?: 'right' } = {}) {
		const h = await this.sees(what);
		if (!h) return so(false, `${this.who}: nothing called ${what} to click on`);
		await this.p.mouse.click(h.x + h.w / 2, h.y + h.h / 2, how);
		await Bun.sleep(256);
		return true;
	}
	async shot(name: string) { if (keep) await this.p.screenshot({ path: join(keep, `${++shots}-${this.who}-${name}.png`) }); }
}
const screen = async (who: string) => {
	const c = await browser.newContext({ viewport: { width: 1280, height: 820 } }), p = await c.newPage(), s = new Screen(p, who);
	if (process.env.RELAY) await p.addInitScript((at) => { Object.assign(globalThis, { chatRelay: at, chatRelayOnly: true }); }, process.env.RELAY);   // as if the two could only meet there
	await p.goto(new URL(first, page_.url).href);
	return s;
};
async function signIn(s: Screen, user: string) {
	await s.click('Server') || await s.click(/matrix\.aza\.network/);
	await s.p.keyboard.press('Meta+a');
	await s.p.keyboard.type(hs);
	await s.p.keyboard.press('Enter');
	await s.sees(/[Pp]assword/, 16384);
	await Bun.sleep(256);
	await s.p.keyboard.type(user);
	await s.p.keyboard.press('Enter');
	await s.p.keyboard.type(PASSWORD);
	await s.p.keyboard.press('Enter');
}
try {
	const [mira, tobi] = await Promise.all([register('mira'), register('tobi')]);
	const { room_id } = await api('POST', '/createRoom', mira, { name: 'kitchen', invite: ['@tobi:test.local'], initial_state: [{ type: 'm.room.encryption', content: { algorithm: 'm.megolm.v1.aes-sha2' } }] });
	await api('POST', `/join/${encodeURIComponent(room_id)}`, tobi, {});
	const [a, b] = await Promise.all([screen('mira'), screen('tobi')]);
	so(await a.sees(/Sign in|Continue|Get started/i, 16384), 'the sign-in is there');
	await a.shot('sign-in');
	await Promise.all([signIn(a, 'mira'), signIn(b, 'tobi')]);
	so(await a.sees(/^kitchen/, 16384), 'mira is signed in and sees her chat');
	so(await b.sees(/^kitchen/, 16384), 'tobi too');
	await a.shot('signed-in');
	await Promise.all([a.click(/^kitchen/), b.click(/^kitchen/)]);
	await a.p.keyboard.type('Is there any coffee left?');
	await a.p.keyboard.press('Enter');
	so(await a.sees(/Is there any coffee left/), 'what she wrote stands there');
	so(await b.sees(/coffee left/, 16384), 'and reached him, encrypted');
	await b.p.keyboard.type('Half a pot ☕️');
	await b.p.keyboard.press('Enter');
	so(await a.sees(/Half a pot/, 16384), 'his answer reached her');
	await a.shot('talk'), await b.shot('talk');

	if (!process.env.ONLY_CALL) {
	// A photo out of the picker, with words under it; a file that is dropped; a video; a voice.
	const photo = join(import.meta.dir, '../build/photo.jpg');
	if (!(await Bun.file(photo).exists())) await Bun.$`magick -size 3000x2000 plasma:teal-orange -quality 90 ${photo}`.quiet();
	await a.click(/^Attach/);
	const [chooser] = await Promise.all([a.p.waitForEvent('filechooser'), a.click(/^Photos$/)]);
	await chooser.setFiles(photo);
	await Bun.sleep(1024);
	await a.shot('photo-waits');
	await a.p.keyboard.type('The new kitchen');
	await a.p.keyboard.press('Enter');
	so(await b.sees(/The new kitchen/, 24576), 'a photo with words under it reached him');
	await Bun.sleep(1024), await b.shot('photo');
	const drop = (s: Screen, name: string, type: string, bytes: Uint8Array) => s.p.evaluate(({ name, type, b }) => { const d = new DataTransfer(); d.items.add(new File([Uint8Array.from(atob(b), (c) => c.charCodeAt(0))], name, { type })); for (const t of ['dragover', 'drop']) dispatchEvent(new DragEvent(t, { dataTransfer: d, bubbles: true, cancelable: true })); }, { name, type, b: Buffer.from(bytes).toString('base64') });
	await drop(b, 'recipe.txt', 'text/plain', new TextEncoder().encode('Flour, water, salt.'));
	await Bun.sleep(512);
	await b.p.keyboard.press('Enter');
	so(await a.sees(/recipe\.txt/, 16384), 'a file he dropped on the window reached her');
	await drop(b, 'walk.mkv', 'video/x-matroska', new Uint8Array(await Bun.file(join(import.meta.dir, '../../tests/portrait.mkv')).arrayBuffer()));   // it goes as an MP4
	await Bun.sleep(2048);
	await b.p.keyboard.press('Enter');
	so(await a.sees(/video/i, 24576, 320), 'his video reached her');
	const film = (await a.hots()).find((h) => /video/i.test(h.name) && h.x > 320 && h.w < 320);
	if (!film) console.log((await a.hots()).filter((h) => h.x > 320).map((h) => `${h.name} ${h.x | 0},${h.y | 0} ${h.w | 0}x${h.h | 0}`));
	await Bun.sleep(1024), await a.shot('video');
	if (film) await a.p.mouse.click(film.x + film.w / 2, film.y + film.h / 2);
	await Bun.sleep(2048), await a.shot('plays');
	so((await a.hots()).some((h) => /Pause|Play/.test(h.name)), 'and it opens and plays');
	await a.p.keyboard.press('Escape');
	await Bun.sleep(512);
	await a.click(/^Record a voice message/);
	await Bun.sleep(2048), await a.shot('listens');
	await a.click(/^Send$/);
	so(await b.sees(/[Vv]oice message/, 16384, 320), 'her voice reached him');
	await b.shot('voice');

	let said = await b.sees(/Voice message/i, 8192, 320);
	for (let was: Hot | undefined; said && was?.y !== said.y; await Bun.sleep(256)) was = said, said = await b.sees(/Voice message/i, 8192, 320);   // once it has come to rest
	if (said) await b.p.mouse.click(said.x + 90, said.y + said.h / 2, { button: 'right' });
	await Bun.sleep(384), await b.shot('menu');
	await b.sees(/^React ❤/), await b.click(/^React ❤/);
	so(await a.sees(/❤/, 16384, 320), 'he reacted, and she sees it');
	}
	// A call: straight from one to the other, both ways.
	const talk = async (s: Screen) => (await s.p.evaluate(() => (globalThis as any).chatCall()))?.[0], until = async (s: Screen, is: (c: any) => unknown, ms = 16384) => { for (const end = Date.now() + ms; ; await Bun.sleep(64)) { const c = await talk(s); if (is(c)) return c ?? true; if (Date.now() > end) return console.log('  ', s.who, JSON.stringify(c)), undefined; } };
	if (!process.env.NO_CALL) {
		await a.click(/^Call$/);
		so(await b.sees(/Join the call/, 16384), 'she calls, and he sees it');
		await b.click(/Join the call/);
		const seen = (c: any) => c?.is === 'connected' && c.voice > 0 && Math.max(...c.frames) > 8 && c.w > 0 && c.shows.camera;
		const [x, y] = await Promise.all([until(a, seen), until(b, seen)]);
		so(x && y, `they see and hear each other (${x?.way}, ${x?.codec})`);
		await Bun.sleep(512), await a.shot('call'), await b.shot('call');
		await a.p.click('.call [data-what=camera]'), await a.p.click('.call [data-what=voice]');
		so(await until(b, (c) => c?.shows.camera === false && c.shows.voice === false), 'she turns both off, and he is told');
		await b.p.click('.call .leave');
		so(await until(a, (c) => !c), 'he leaves, and she is alone');
		await a.p.click('.call .leave');
		so(await b.sees(/^Call$/, 16384), 'she leaves too, and nobody is in it');
	}
	const at = Date.now();
	await a.p.reload();
	so(await a.sees(/^kitchen/, 16384), `after a reload she is still signed in (${Date.now() - at} ms)`);
	await a.click(/^kitchen/);
	so(await a.sees(/Half a pot/), 'and reads what was said');
	await a.shot('again');
	const second = new Screen(await a.p.context().newPage(), 'mira’s second tab');
	await second.p.goto(new URL(first, page_.url).href);
	so(await second.sees(/^kitchen/, 16384), 'a second tab has the same account');
	await a.click(/^Settings/);
	await a.click(/^Sign out/);
	await Bun.sleep(512), await a.shot('sign-out');
	await a.click(/^Sign out/);
	await Bun.sleep(512), await a.shot('sure');
	await a.click(/^Sign out/);
	so(await a.sees(/^Sign in/, 16384), 'she signs out');
	so(await second.sees(/^Sign in/, 16384), 'and so does her other tab');
} finally {
	await Promise.race([browser.close(), Bun.sleep(4000)]);
	page_.stop(true);
	await stop();
}
console.log(bad ? `${bad} wrong` : 'all good');
process.exit(bad ? 1 : 0);
