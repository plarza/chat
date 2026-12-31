// The gateway between a homeserver and a made-up Apple: node push/test.mjs GATEWAY. LIVE=1: and Apple itself, with a key it doesn't know.
import { spawn } from 'node:child_process';
import { generateKeyPairSync, verify } from 'node:crypto';
import { mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import http from 'node:http';
import http2 from 'node:http2';
import { connect } from 'node:net';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

let bad = 0;
const so = (is, what) => (console.log(`${is ? '✓' : '✗'} ${what}`), is || bad++);
const { privateKey, publicKey } = generateKeyPairSync('ec', { namedCurve: 'P-256' }), dir = mkdtempSync(join(tmpdir(), 'push-'));
writeFileSync(join(dir, 'key.p8'), privateKey.export({ type: 'pkcs8', format: 'pem' }));
const seen = [], sessions = new Set();
let how = () => ({ status: 200 });
const apple = http2.createServer({ settings: { maxConcurrentStreams: process.env.BENCH ? 1000 : 8 } });
apple.on('session', (s) => (sessions.add(s), s.on('close', () => sessions.delete(s)), s.on('error', () => {})));
apple.on('stream', (s, h) => {
	let body = '';
	s.on('error', () => {});
	s.on('data', (d) => (body += d)).on('end', () => {
		const one = { h, body: JSON.parse(body), token: h[':path'].split('/').at(-1), session: s.session };
		seen.push(one);
		const { status, json, headers, late = 0, never } = how(one, seen.length);
		if (never) return;
		setTimeout(() => { if (s.destroyed) return; s.respond({ ':status': status, 'apns-id': 'x', ...headers }); s.end(json ? JSON.stringify(json) : ''); }, late);
	});
});
await new Promise((r) => apple.listen(0, '127.0.0.1', r));
const free = () => new Promise((r) => { const s = http.createServer().listen(0, '127.0.0.1', () => { const { port } = s.address(); s.close(() => r(port)); }); });
const start = async (more) => {
	const port = await free(), p = spawn(process.argv[2], { env: { PUSH_LISTEN: `127.0.0.1:${port}`, APNS_KEY_FILE: join(dir, 'key.p8'), APNS_KEY_ID: 'KEY1234567', APNS_TEAM_ID: 'TEAM123456', SSL_CERT_FILE: process.env.SSL_CERT_FILE ?? '/etc/ssl/cert.pem', ...more }, stdio: ['ignore', 'inherit', 'pipe'] });
	p.on('exit', (code) => code && console.log('it ended', code, p.said)), p.said = '', p.stderr.on('data', (d) => (p.said += d));
	for (let i = 0; i < 200 && !/listen/i.test(p.said); i++) await new Promise((r) => setTimeout(r, 16));
	return { port, p };
};
const at = `http://127.0.0.1:${apple.address().port}`, { port, p } = await start({ APNS_PRODUCTION: at, APNS_SANDBOX: at });
const agent = new http.Agent({ keepAlive: true });
const ask = (body, { method = 'POST', path = '/_matrix/push/v1/notify', headers = {}, chunked } = {}, to = port) => new Promise((yes, no) => {
	const text = body === undefined ? '' : typeof body === 'string' ? body : JSON.stringify(body), r = http.request({ port: to, method, path, agent, headers: chunked ? headers : { 'content-length': Buffer.byteLength(text), ...headers } }, (a) => { let s = ''; a.on('data', (d) => (s += d)).on('end', () => yes({ status: a.statusCode, body: s ? JSON.parse(s) : undefined })); });
	r.on('error', no);
	if (chunked) for (let i = 0; i < text.length; i += 37) r.write(text.slice(i, i + 37));
	r.end(chunked ? undefined : text);
});
const token = (n) => n.toString(16).padStart(64, 'a'), device = (n, more) => ({ app_id: 'network.aza.chat.ios', pushkey: token(n), pushkey_ts: 1700000000, ...more });
const n = (devices, more) => ({ notification: { event_id: '$event:x', room_id: '!room:x', room_name: 'Kitchen “☕️”', counts: { unread: 3 }, devices, ...more } });

if (process.env.BENCH) {                                      // how much it takes: on Linux
	const { readFileSync, statSync } = await import('node:fs'), stat = () => { const f = readFileSync(`/proc/${p.pid}/stat`, 'utf8').split(' '); return (+f[13] + +f[14]) * 10; }, held = () => +readFileSync(`/proc/${p.pid}/status`, 'utf8').match(/VmRSS:\s+(\d+)/)[1] / 1024;
	const idle = held(), one = [];
	for (let i = 0; i < 500; i++) { const t0 = performance.now(); await ask(n([device(i)], { event_id: `$o${i}` })); one.push(performance.now() - t0); }
	const c0 = stat(), t0 = performance.now(), took = [];
	let k = 0;
	await Promise.all(Array.from({ length: 64 }, async () => { while (k < 20000) { const i = k++, t1 = performance.now(); await ask(n([device(i)], { event_id: `$b${i}` })); took.push(performance.now() - t1); } }));
	const ms = performance.now() - t0, q = (a, x) => a.sort((l, r) => l - r)[Math.floor(a.length * x)].toFixed(2);
	console.log(`alone ${q(one, .5)} ms (p99 ${q(one, .99)}); 64 at once: ${Math.round(20000 / ms * 1e3)} a second, p99 ${q(took, .99)} ms; CPU ${((stat() - c0) / 20).toFixed(1)} µs each; memory ${idle.toFixed(1)} → ${held().toFixed(1)} MB; program ${(statSync(process.argv[2]).size / 1024).toFixed(0)} KB`);
	p.kill(), process.exit(0);
}
let r = await ask(n([device(1, { tweaks: { sound: 'default' } })]));
so(r.status === 200 && JSON.stringify(r.body) === '{"rejected":[]}', 'a message goes on to Apple');
const { h, body } = seen[0], [a, b, c] = h.authorization.slice(7).split('.');
so(JSON.stringify(body) === JSON.stringify({ aps: { alert: { title: 'Kitchen “☕️”', body: 'New message' }, 'mutable-content': 1, sound: 'default', 'thread-id': '!room:x', badge: 3 }, room_id: '!room:x', event_id: '$event:x' }), 'with what the extension needs, and no more');
so(h[':method'] === 'POST' && h[':path'] === `/3/device/${token(1)}` && h['apns-topic'] === 'network.aza.chat' && h['apns-push-type'] === 'alert' && h['apns-priority'] === '10' && h['apns-collapse-id'] === '$event:x' && h['content-type'] === 'application/json', 'under the right headers');
const claims = JSON.parse(Buffer.from(b, 'base64url')), head = JSON.parse(Buffer.from(a, 'base64url'));
so(verify('sha256', Buffer.from(`${a}.${b}`), { key: publicKey, dsaEncoding: 'ieee-p1363' }, Buffer.from(c, 'base64url')) && head.alg === 'ES256' && head.kid === 'KEY1234567' && claims.iss === 'TEAM123456' && Math.abs(claims.iat - Date.now() / 1000) < 5, 'signed as the team');
await ask(n([device(2)], { event_id: undefined, room_name: undefined }));
so(JSON.stringify(seen.at(-1).body) === '{"aps":{"badge":3}}' && seen.at(-1).h['apns-priority'] === '5' && seen.at(-1).h['apns-collapse-id'] === 'badge', 'a count alone sets the badge, quietly');
await ask(n([device(2)], { prio: 'low', room_name: undefined, counts: undefined }));
so(seen.at(-1).h['apns-priority'] === '5' && seen.at(-1).body.aps.alert.title === 'Chat' && !('badge' in seen.at(-1).body.aps), 'low priority is quiet, a chat without a name is Chat');
so(new Set(seen.map((s) => s.session)).size === 1 && new Set(seen.map((s) => s.h.authorization)).size === 1, 'all over one connection, with one signature');
r = await ask(n([device(3, { app_id: 'other' }), device(4, { pushkey: '../../etc' }), device(5)]));
so(JSON.stringify(r.body.rejected) === JSON.stringify([token(3), '../../etc']) && seen.at(-1).token === token(5), "another app's token and what isn't one are turned down");
how = () => ({ status: 410, json: { reason: 'Unregistered', timestamp: 1700000001000 } });
so((await ask(n([device(6)]))).body.rejected[0] === token(6), 'a phone that has no Chat any more is forgotten');
so((await ask(n([device(6, { pushkey_ts: 1700000002 })]))).body.rejected.length === 0, 'unless it registered again since');
how = () => ({ status: 400, json: { reason: 'BadTopic' } });
so((await ask(n([device(7)]))).body.rejected.length === 0 && p.said.includes('400 BadTopic'), 'a mistake of ours is logged, and the phone kept');
let was = seen.length;
how = (_, k) => (k === was + 1 ? { status: 503, headers: { 'retry-after': '1' } } : { status: 200 });
let t = Date.now();
so((await ask(n([device(8)]))).status === 200 && seen.length === was + 2 && Date.now() - t >= 990, 'when Apple is busy it is asked again, when it said');
how = () => ({ status: 429 });
r = await ask(n([device(9)]));
so(r.status === 502 && r.body.errcode === 'M_UNKNOWN', "and when that's too long the homeserver hears");
was = seen.length, how = (_, k) => (k === was + 1 ? { status: 403, json: { reason: 'ExpiredProviderToken' } } : { status: 200 });
so((await ask(n([device(10)]))).status === 200 && seen.at(-1).h.authorization !== seen.at(-2).h.authorization, 'a signature Apple finds too old is made anew');
was = seen.length, how = (_, k) => { if (k === was + 1) { setTimeout(() => { for (const s of sessions) s.destroy(); }, 10); return { never: true }; } return { status: 200 }; };
so((await ask(n([device(11)]))).status === 200 && seen.length === was + 2, 'a connection that breaks is made again, and nothing is lost');
was = seen.length, how = (_, k) => { if (k === was + 1) for (const s of sessions) s.goaway(0); return { status: 200, late: 20 }; };
await ask(n([device(12)])), r = await ask(n([device(13)]));
so(r.status === 200 && seen.length === was + 2 && seen.at(-1).session !== seen.at(-2).session, 'when Apple wants to close one, the next goes over another');
how = () => ({ status: 200, late: Math.random() * 30 }), was = seen.length;
const many = await Promise.all(Array.from({ length: 200 }, (_, i) => ask(n([device(1000 + i)], { event_id: `$e${i}` }))));
so(many.every((x) => x.status === 200) && seen.length === was + 200 && new Set(seen.slice(was).map((s) => s.token)).size === 200, 'two hundred at once');
so((await ask('{')).body.errcode === 'M_NOT_JSON' && (await ask('{}')).body.errcode === 'M_BAD_JSON' && (await ask(undefined, { method: 'GET' })).status === 405 && (await ask({}, { path: '/' })).status === 404 && (await ask('x'.repeat(70000))).status === 413, 'what it is asked wrongly it says');
so((await ask(n([device(14)]), { chunked: true })).status === 200 && seen.at(-1).token === token(14), 'a body that comes in chunks');
so((await ask({ notification: { devices: [] } })).status === 200 && (await ask({ notification: {} })).status === 200, 'nobody to tell');
const raw = (text) => new Promise((yes) => { let s = ''; const k = connect(port, '127.0.0.1', () => k.end(text)); k.on('data', (d) => (s += d)).on('close', () => yes(s)).on('error', () => yes(s)); });
so((await raw('nonsense\r\n\r\n')).startsWith('HTTP/1.1 400') && (await raw(`GET / HTTP/1.1\r\nx: ${'y'.repeat(40000)}`)).startsWith('HTTP/1.1 431') && (await raw('POST /_matrix/push/v1/notify HTTP/1.1\r\ncontent-length: 2\r\n\r\n{}POST / HTTP/1.1\r\nconnection: close\r\n\r\n')).match(/HTTP\/1\.1 /g).length === 2, 'broken and doubled requests');
for (let i = 0; i < 300; i++) { const junk = Buffer.from(Array.from({ length: Math.floor(Math.random() * 300) }, () => Math.floor(Math.random() * 256))); await raw(i % 2 ? junk : Buffer.concat([Buffer.from('POST /_matrix/push/v1/notify HTTP/1.1\r\ntransfer-encoding: chunked\r\n\r\n'), junk])); }
so((await ask(n([device(15)]))).status === 200, 'three hundred of nonsense do no harm');
if (process.env.LIVE) {
	const live = await start({});
	t = Date.now(), r = await ask(n([device(1), device(2, { app_id: 'network.aza.chat.ios.dev' })]), {}, live.port);
	so(r.status === 200 && (live.p.said.match(/403 InvalidProviderToken/g) ?? []).length === 2, `Apple itself answers, both of its services (${Date.now() - t} ms)`), live.p.said.includes('InvalidProviderToken') || console.log(live.p.said);
	live.p.kill();
}
how = () => ({ status: 200, late: 300 });
const last = ask(n([device(16)]));
await new Promise((x) => setTimeout(x, 100)), p.kill('SIGTERM');
so((await last).status === 200 && (await new Promise((x) => p.on('exit', x))) === 0, 'told to stop, it finishes first');
if (/runtime error|Sanitizer/.test(p.said)) so(false, p.said);
rmSync(dir, { recursive: true }), console.log(bad ? `${bad} wrong` : 'all good'), process.exit(bad ? 1 : 0);
