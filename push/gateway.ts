// Chat's push gateway: the Matrix Push Gateway API, in front of Apple's push service.
//
// The homeserver posts each notification here, and this hands it on to Apple for the phone. The
// app's pushers ask for event ids only, so nothing anyone wrote passes through: the phone's
// notification extension fetches the message and decrypts it itself.
//
// Environment: APNS_KEY_FILE (the team's .p8 key), APNS_KEY_ID, APNS_TEAM_ID, and optionally
// APNS_TOPIC (the app's bundle id), HOST and PORT. APNS_PRODUCTION and APNS_SANDBOX replace
// Apple's addresses, for tests.

import { connect, constants, type ClientHttp2Session } from 'node:http2';
import { readFileSync } from 'node:fs';

function need(name: string): string {
	const v = process.env[name];
	if (!v) throw new Error(`${name} isn't set`);
	return v;
}

const keyId = need('APNS_KEY_ID');
const team = need('APNS_TEAM_ID');
const topic = process.env.APNS_TOPIC ?? 'network.aza.chat';
const production = process.env.APNS_PRODUCTION ?? 'https://api.push.apple.com';
const sandbox = process.env.APNS_SANDBOX ?? 'https://api.sandbox.push.apple.com';

/** Which of Apple's services each app id's tokens belong to: TestFlight and App Store builds, or Xcode's. */
const apps: Record<string, string> = {
	'network.aza.chat.ios': production,
	'network.aza.chat.ios.dev': sandbox
};

// ---------------------------------------------------------------------------------------------
// Apple's token: a JWT signed with the team's key, which Apple wants reused for up to an hour.
// ---------------------------------------------------------------------------------------------

const key = await crypto.subtle.importKey(
	'pkcs8',
	Buffer.from(
		readFileSync(need('APNS_KEY_FILE'), 'utf8')
			.replace(/-----[^-]+-----/g, '')
			.replace(/\s+/g, ''),
		'base64'
	),
	{ name: 'ECDSA', namedCurve: 'P-256' },
	false,
	['sign']
);

const b64url = (b: ArrayBuffer | Uint8Array | string) => Buffer.from(typeof b === 'string' ? b : new Uint8Array(b)).toString('base64url');

let jwt: { at: number; token: string } | undefined;

async function bearer(): Promise<string> {
	const now = Math.floor(Date.now() / 1000);
	if (jwt && now - jwt.at < 40 * 60) return jwt.token;
	const head = `${b64url(JSON.stringify({ alg: 'ES256', kid: keyId }))}.${b64url(JSON.stringify({ iss: team, iat: now }))}`;
	const sig = await crypto.subtle.sign({ name: 'ECDSA', hash: 'SHA-256' }, key, new TextEncoder().encode(head));
	jwt = { at: now, token: `${head}.${b64url(sig)}` };
	return jwt.token;
}

// ---------------------------------------------------------------------------------------------
// One HTTP/2 connection per Apple service, made again when it drops.
// ---------------------------------------------------------------------------------------------

const sessions = new Map<string, ClientHttp2Session>();

function session(origin: string): ClientHttp2Session {
	const open = sessions.get(origin);
	if (open && !open.closed && !open.destroyed) return open;
	const s = connect(origin);
	s.on('error', (e) => console.warn(`[apns] ${origin}: ${e.message}`));
	s.on('close', () => sessions.get(origin) === s && sessions.delete(origin));
	// Quiet for a while: let it go rather than keep it open for nothing.
	s.setTimeout(10 * 60_000, () => s.close());
	sessions.set(origin, s);
	return s;
}

async function apns(origin: string, token: string, payload: unknown, priority: 5 | 10): Promise<{ status: number; reason?: string }> {
	const auth = await bearer();
	return new Promise((resolve, reject) => {
		const req = session(origin).request({
			[constants.HTTP2_HEADER_METHOD]: 'POST',
			[constants.HTTP2_HEADER_PATH]: `/3/device/${token}`,
			authorization: `bearer ${auth}`,
			'apns-topic': topic,
			'apns-push-type': 'alert',
			'apns-priority': String(priority),
			'content-type': 'application/json'
		});
		let status = 0;
		let body = '';
		req.setEncoding('utf8');
		req.on('response', (h) => (status = Number(h[constants.HTTP2_HEADER_STATUS])));
		req.on('data', (c: string) => (body += c));
		req.on('end', () => {
			let reason: string | undefined;
			try {
				reason = body ? (JSON.parse(body) as { reason?: string }).reason : undefined;
			} catch {}
			resolve({ status, reason });
		});
		req.on('error', reject);
		req.setTimeout(15_000, () => req.close(constants.NGHTTP2_CANCEL));
		req.end(JSON.stringify(payload));
	});
}

// ---------------------------------------------------------------------------------------------
// The push gateway API.
// ---------------------------------------------------------------------------------------------

interface Device {
	app_id: string;
	pushkey: string;
	tweaks?: { sound?: string; highlight?: boolean };
}

interface Notification {
	event_id?: string;
	room_id?: string;
	room_name?: string;
	sender_display_name?: string;
	prio?: 'high' | 'low';
	counts?: { unread?: number; missed_calls?: number };
	devices?: Device[];
}

/**
 * What Apple shows until the extension has the message: a placeholder it replaces. A
 * notification without an event (the count changed, say read on another device) only sets the
 * badge.
 */
function payload(n: Notification, d: Device): Record<string, unknown> {
	const badge = n.counts?.unread;
	if (!n.event_id) return { aps: { badge: badge ?? 0 } };
	return {
		aps: {
			alert: { title: n.room_name ?? 'Chat', body: 'New message' },
			'mutable-content': 1,
			...(d.tweaks?.sound ? { sound: 'default' } : {}),
			...(badge !== undefined ? { badge } : {}),
			...(n.room_id ? { 'thread-id': n.room_id } : {})
		},
		room_id: n.room_id,
		event_id: n.event_id
	};
}

/** Apple's answers that mean the token will never work again, so the homeserver drops the pusher. */
const gone = new Set(['BadDeviceToken', 'DeviceTokenNotForTopic', 'Unregistered', 'ExpiredToken']);

async function notify(n: Notification): Promise<string[]> {
	const rejected: string[] = [];
	await Promise.all(
		(n.devices ?? []).map(async (d) => {
			const origin = apps[d.app_id];
			if (!origin || !/^[0-9a-f]{64,200}$/i.test(d.pushkey)) return void rejected.push(d.pushkey);
			try {
				const r = await apns(origin, d.pushkey, payload(n, d), n.prio === 'low' || !n.event_id ? 5 : 10);
				if (r.status === 410 || (r.reason && gone.has(r.reason))) rejected.push(d.pushkey);
				else if (r.status !== 200) console.warn(`[apns] ${r.status} ${r.reason ?? ''} for ${d.app_id}`);
			} catch (e) {
				console.warn(`[apns] ${d.app_id}: ${(e as Error).message}`);
			}
		})
	);
	return rejected;
}

const json = (body: unknown, status = 200) => Response.json(body, { status });

const server = Bun.serve({
	hostname: process.env.HOST ?? '127.0.0.1',
	port: Number(process.env.PORT ?? 8095),
	async fetch(req) {
		const { pathname } = new URL(req.url);
		if (pathname === '/_matrix/push/v1/notify') {
			if (req.method !== 'POST') return json({ errcode: 'M_UNRECOGNIZED', error: 'POST only' }, 405);
			let body: { notification?: Notification };
			try {
				body = await req.json();
			} catch {
				return json({ errcode: 'M_NOT_JSON', error: 'Not JSON' }, 400);
			}
			if (!body.notification) return json({ errcode: 'M_BAD_JSON', error: 'No notification' }, 400);
			return json({ rejected: await notify(body.notification) });
		}
		if (pathname === '/') return new Response('Chat push gateway\n');
		return json({ errcode: 'M_UNRECOGNIZED', error: 'Unrecognized request' }, 404);
	}
});

console.log(`[push] listening on ${server.hostname}:${server.port}`);
