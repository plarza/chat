// Pictures of every kind, from one screen to another and back out of the store: each is drawn itself and not only its blur, opens whole on both sides, and is never fetched twice.
// `bun web/tests/pictures.ts [PICTURES]`, after web/make.sh. PLAIN=1: in a chat that isn't encrypted, where the server makes the small ones.
import { join } from 'node:path';
import { Chrome } from './chrome';
import { drop, Screen, serve, signIn, so, wrong } from './screen';
import { homeserver, PASSWORD } from '../../ios/tests/real';

const root = process.env.SITE ?? join(import.meta.dir, '../build/page'), made = join(import.meta.dir, '../build/pictures');
if (!(await Bun.file(join(made, 'still.avif')).exists())) await Bun.$`sh -ec ${'mkdir -p "$0"; cd "$0"; magick -size 2000x3000 plasma:teal-orange -quality 90 photo.jpg; magick -size 640x480 gradient:none-red PNG32:clear.png; magick -size 900x700 plasma:red-yellow flat.webp; magick -delay 30 -loop 0 -size 300x200 plasma:red-blue plasma:green-blue moves.gif; sips -s format avif photo.jpg --out still.avif'} ${made}`.quiet();
const std = join(import.meta.dir, '../../.deps/std/engine/tests');
const all = [['photo.jpg', 'image/jpeg', made], ['clear.png', 'image/png', made], ['flat.webp', 'image/webp', made], ['still.avif', 'image/avif', made], ['moves.gif', 'image/gif', made], ['moves.avif', 'image/avif', std]] as const;

const { url, stop } = await homeserver(), fetched: string[] = [];
const hs = Bun.serve({ port: 0, idleTimeout: 0, async fetch(r) {
	const u = new URL(r.url), headers = new Headers(r.headers), who = headers.get('authorization')?.slice(-6) ?? '';
	headers.delete('host');
	const a = await fetch(url + u.pathname + u.search, { method: r.method, headers, body: r.body ? await r.arrayBuffer() : undefined, decompress: false });
	if (r.method === 'GET' && /media\/(download|thumbnail)/.test(u.pathname)) fetched.push(`${who} ${a.status} ${u.pathname.split('/').pop()}${u.search}`);
	return new Response(await a.arrayBuffer(), { status: a.status, headers: a.headers });
} });
const at = `http://localhost:${hs.port}`;
const api = async (method: string, path: string, token = '', body?: unknown) => (await (await fetch(`${url}/_matrix/client/v3${path}`, { method, headers: { authorization: `Bearer ${token}` }, body: body ? JSON.stringify(body) : undefined })).json()) as any;
const register = async (username: string) => { const all = { username, password: PASSWORD }, { session } = await api('POST', '/register', '', all); return (await api('POST', '/register', '', { ...all, auth: { type: 'm.login.registration_token', token: 'real', session } })).access_token as string; };
const browser = await Chrome.opens('--enable-unsafe-webgpu', '--use-angle=metal'), page = serve(root);
const screen = async (who: string) => { const s = new Screen(await (await browser.person()).tab(), who); await s.p.goes(page.url.href); return s; };
const OPENS = /^Open (the |h)?(photo|picture|GIF|image)/i, unread = (s: Screen) => s.says.filter((m) => m.includes('[photo] not readable'));
try {
	const [mira, tobi] = await Promise.all([register('mira'), register('tobi')]);
	// A chat to each picture: side by side they would be one message of several.
	for (const [name] of all) {
		const { room_id } = await api('POST', '/createRoom', mira, { name, invite: ['@tobi:test.local'], initial_state: process.env.PLAIN ? [] : [{ type: 'm.room.encryption', content: { algorithm: 'm.megolm.v1.aes-sha2' } }] });
		await api('POST', `/join/${encodeURIComponent(room_id)}`, tobi, {});
	}
	const both = await Promise.all([screen('mira'), screen('tobi')]), [a, b] = both;
	await Promise.all([signIn(a, 'mira', at), signIn(b, 'tobi', at)]);
	const chat = (name: string) => new RegExp(`^${name.replace('.', '\\.')}`);
	const opens = async (s: Screen, name: string) => {
		const h = await s.sees(OPENS, 16384, 320);
		if (!h) return so(false, `${s.who}: ${name} is there to open`);
		await Bun.sleep(512), await s.shot(name);
		await s.p.click(h.x + h.w / 2, h.y + h.h / 2);
		const there = await s.sees(/^Download$/, 4096);
		await Bun.sleep(1024), await s.shot(`${name}-whole`);
		const again = (await s.hots()).some((h) => h.name === 'Try again');
		await s.p.press('Escape'), await Bun.sleep(512);
		return there && !again;
	};
	for (const [name, type, from] of all) {
		await Promise.all(both.map((s) => s.click(chat(name))));
		await drop(a, name, type, new Uint8Array(await Bun.file(join(from, name)).arrayBuffer()));
		await Bun.sleep(1024), await a.p.press('Enter');
		await Bun.sleep(1024);
		const [hers, his] = await Promise.all([opens(a, name), opens(b, name)]);
		so(hers && his, `${name} opens whole for both`);
	}
	so(!both.some((s) => unread(s).length), 'every one of them could be read');
	const refused = fetched.filter((f) => !/ 200 /.test(f));
	so(!refused.length, `the server had each that was asked for ${refused.slice(0, 2)}`);
	const twice = fetched.filter((f, i) => fetched.indexOf(f) !== i);
	so(!twice.length, `none was fetched twice ${twice.slice(0, 2)}`);
	const before = new Set(fetched.splice(0));
	await Promise.all(both.map((s) => s.p.again()));
	for (const [name] of all) { await Promise.all(both.map((s) => s.click(chat(name)))); await Bun.sleep(384); await Promise.all(both.map((s) => s.shot(`${name}-again`))); }
	// What moves may be asked for standing still, once: no other copy does for that.
	const anew = fetched.filter((f, i) => before.has(f) || !f.includes('?') || fetched.indexOf(f) !== i);
	so(!anew.length && fetched.length <= 4, `after a reload they are all there, and nothing is fetched again ${anew.slice(0, 3)}`);
	so(!both.some((s) => unread(s).length), 'and read again');
} finally { await browser.closes(), page.stop(true), hs.stop(true), await stop(); }
console.log(wrong() ? `${wrong()} wrong` : 'all good');
process.exit(wrong() ? 1 : 0);
