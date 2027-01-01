// The C app in Chrome on a real homeserver with real encryption: one person's screen used with a mouse and a keyboard, and what came of it looked for on the other's.
// `bun web/tests/real.ts [PICTURES]`, after web/make.sh. The homeserver is a throwaway one (ios/tests/real.ts).
import { join } from 'node:path';
import { Chrome } from './chrome';
import { drop, Screen, serve, signIn, so, wrong, type Hot } from './screen';
import { homeserver, PASSWORD } from '../../ios/tests/real';

// SITE=DIR: the built site, as it is served, instead of web/build/page.
const site = process.env.SITE, root = site ?? join(import.meta.dir, '../build/page'), first = '/';
const browser = await Chrome.opens('--enable-unsafe-webgpu', '--use-angle=metal', '--use-fake-device-for-media-stream', '--use-fake-ui-for-media-stream');
const { url: hs, stop } = await homeserver();
const api = async (method: string, path: string, token = '', body?: unknown) => (await (await fetch(`${hs}/_matrix/client/v3${path}`, { method, headers: { authorization: `Bearer ${token}` }, body: body ? JSON.stringify(body) : undefined })).json()) as any;
const register = async (user: string) => {
	const all = { username: user, password: PASSWORD, initial_device_display_name: 'by hand' }, { session } = await api('POST', '/register', '', all);
	return (await api('POST', '/register', '', { ...all, auth: { type: 'm.login.registration_token', token: 'real', session } })).access_token as string;
};
const page_ = serve(root);

const screen = async (who: string) => {
	const p = await (await browser.person()).tab(), s = new Screen(p, who);
	if (process.env.RELAY) await p.first(`chatRelay = ${JSON.stringify(process.env.RELAY)}, chatRelayOnly = true`);   // as if the two could only meet there
	await p.goes(new URL(first, page_.url).href);
	return s;
};
try {
	const [mira, tobi] = await Promise.all([register('mira'), register('tobi')]);
	const { room_id } = await api('POST', '/createRoom', mira, { name: 'kitchen', invite: ['@tobi:test.local'], initial_state: [{ type: 'm.room.encryption', content: { algorithm: 'm.megolm.v1.aes-sha2' } }] });
	await api('POST', `/join/${encodeURIComponent(room_id)}`, tobi, {});
	const [a, b] = await Promise.all([screen('mira'), screen('tobi')]);
	so(await a.sees(/Sign in|Continue|Get started/i, 16384), 'the sign-in is there');
	await a.shot('sign-in');
	await Promise.all([signIn(a, 'mira', hs), signIn(b, 'tobi', hs)]);
	so(await a.sees(/^kitchen/, 16384), 'mira is signed in and sees her chat');
	so(await b.sees(/^kitchen/, 16384), 'tobi too');
	await a.shot('signed-in');
	await Promise.all([a.click(/^kitchen/), b.click(/^kitchen/)]);
	await a.p.type('Is there any coffee left?');
	await a.p.press('Enter');
	so(await a.sees(/Is there any coffee left/), 'what she wrote stands there');
	so(await b.sees(/coffee left/, 16384), 'and reached him, encrypted');
	await b.p.type('Half a pot ☕️');
	await b.p.press('Enter');
	so(await a.sees(/Half a pot/, 16384), 'his answer reached her');
	await a.shot('talk'), await b.shot('talk');

	if (!process.env.ONLY_CALL) {
	// A photo out of the picker, with words under it; a file that is dropped; a video; a voice.
	const photo = join(import.meta.dir, '../build/photo.jpg');
	if (!(await Bun.file(photo).exists())) await Bun.$`magick -size 3000x2000 plasma:teal-orange -quality 90 ${photo}`.quiet();
	await a.click(/^Attach/);
	await a.p.picks(() => a.click(/^Photos$/), photo);
	await Bun.sleep(1024);
	await a.shot('photo-waits');
	await a.p.type('The new kitchen');
	await a.p.press('Enter');
	so(await b.sees(/The new kitchen/, 24576), 'a photo with words under it reached him');
	await Bun.sleep(1024), await b.shot('photo');
	await drop(b, 'recipe.txt', 'text/plain', new TextEncoder().encode('Flour, water, salt.'));
	await Bun.sleep(512);
	await b.p.press('Enter');
	so(await a.sees(/recipe\.txt/, 16384), 'a file he dropped on the window reached her');
	await drop(b, 'walk.mkv', 'video/x-matroska', new Uint8Array(await Bun.file(join(import.meta.dir, '../../tests/portrait.mkv')).arrayBuffer()));   // it goes as an MP4
	await Bun.sleep(2048);
	await b.p.press('Enter');
	so(await a.sees(/video/i, 24576, 320), 'his video reached her');
	const film = (await a.hots()).find((h) => /video/i.test(h.name) && h.x > 320 && h.w < 320);
	if (!film) console.log((await a.hots()).filter((h) => h.x > 320).map((h) => `${h.name} ${h.x | 0},${h.y | 0} ${h.w | 0}x${h.h | 0}`));
	await Bun.sleep(1024), await a.shot('video');
	if (film) await a.p.click(film.x + film.w / 2, film.y + film.h / 2);
	await Bun.sleep(2048), await a.shot('plays');
	so((await a.hots()).some((h) => /Pause|Play/.test(h.name)), 'and it opens and plays');
	await a.p.press('Escape');
	await Bun.sleep(512);
	await a.click(/^Record a voice message/);
	await Bun.sleep(2048), await a.shot('listens');
	await a.click(/^Send$/);
	so(await b.sees(/[Vv]oice message/, 16384, 320), 'her voice reached him');
	await b.shot('voice');

	let said = await b.sees(/Voice message/i, 8192, 320);
	for (let was: Hot | undefined; said && was?.y !== said.y; await Bun.sleep(256)) was = said, said = await b.sees(/Voice message/i, 8192, 320);   // once it has come to rest
	if (said) await b.p.click(said.x + 90, said.y + said.h / 2, 'right');
	await Bun.sleep(384), await b.shot('menu');
	await b.sees(/^React ❤/), await b.click(/^React ❤/);
	so(await a.sees(/❤/, 16384, 320), 'he reacted, and she sees it');
	}
	// A call: straight from one to the other, both ways.
	const talk = async (s: Screen) => (await s.p.run(() => (globalThis as any).chatCall()))?.[0], until = async (s: Screen, is: (c: any) => unknown, ms = 16384) => { for (const end = Date.now() + ms; ; await Bun.sleep(64)) { const c = await talk(s); if (is(c)) return c ?? true; if (Date.now() > end) return console.log('  ', s.who, JSON.stringify(c)), undefined; } };
	if (!process.env.NO_CALL) {
		await a.click(/^Call$/);
		so(await b.sees(/Join the call/, 16384), 'she calls, and he sees it');
		await b.click(/Join the call/);
		const seen = (c: any) => c?.is === 'connected' && c.voice > 0 && Math.max(...c.frames) > 8 && c.w > 0 && c.shows.camera;
		const [x, y] = await Promise.all([until(a, seen), until(b, seen)]);
		so(x && y, `they see and hear each other (${x?.way}, ${x?.codec})`);
		await Bun.sleep(512), await a.shot('call'), await b.shot('call');
		await a.p.clickOn('.call [data-what=camera]'), await a.p.clickOn('.call [data-what=voice]');
		so(await until(b, (c) => c?.shows.camera === false && c.shows.voice === false), 'she turns both off, and he is told');
		await b.p.clickOn('.call .leave');
		so(await until(a, (c) => !c), 'he leaves, and she is alone');
		await a.p.clickOn('.call .leave');
		so(await b.sees(/^Call$/, 16384), 'she leaves too, and nobody is in it');
	}
	const at = Date.now();
	await a.p.again();
	so(await a.sees(/^kitchen/, 16384), `after a reload she is still signed in (${Date.now() - at} ms)`);
	await a.click(/^kitchen/);
	so(await a.sees(/Half a pot/), 'and reads what was said');
	await a.shot('again');
	const second = new Screen(await a.p.person.tab(), 'mira’s second tab');
	await second.p.goes(new URL(first, page_.url).href);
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
	await browser.closes();
	page_.stop(true);
	await stop();
}
console.log(wrong() ? `${wrong()} wrong` : 'all good');
process.exit(wrong() ? 1 : 0);
