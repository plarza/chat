// What the benchmark runs the app behind: a build served as the front door serves it
// (precompressed copies, the same cache headers, no validators), and the homeserver through a
// proxy. Both share one simulated link, so the page and the SDK's worker see the same network:
// a round trip before each response, and one downlink every byte goes through.

import http from 'node:http';
import { promises as fs } from 'node:fs';
import path from 'node:path';

export interface Link {
	/** Round trip, ms. */
	rtt: number;
	/** Downlink, bytes per second (0: unlimited). */
	down: number;
}

const link: Link = { rtt: 0, down: 0 };
export function setLink(l: Partial<Link>) {
	Object.assign(link, { rtt: 0, down: 0 }, l);
}
/** Bytes sent to the browser since the last reset, by server. */
export const sent = { app: 0, hs: 0 };

// One downlink for everything: a byte can go once the ones before it have.
let free = 0;
async function through(res: http.ServerResponse, chunk: Buffer, who: 'app' | 'hs') {
	sent[who] += chunk.length;
	if (link.down) {
		const now = performance.now();
		free = Math.max(free, now) + (chunk.length / link.down) * 1000;
		const wait = free - now;
		if (wait > 1) await new Promise((r) => setTimeout(r, wait));
	}
	if (!res.write(chunk)) await new Promise((r) => res.once('drain', r));
}
const roundTrip = () => (link.rtt ? new Promise((r) => setTimeout(r, link.rtt)) : Promise.resolve());

const TYPES: Record<string, string> = {
	'.html': 'text/html; charset=utf-8',
	'.js': 'text/javascript; charset=utf-8',
	'.mjs': 'text/javascript; charset=utf-8',
	'.css': 'text/css; charset=utf-8',
	'.json': 'application/json',
	'.wasm': 'application/wasm',
	'.svg': 'image/svg+xml',
	'.png': 'image/png',
	'.jpg': 'image/jpeg',
	'.woff2': 'font/woff2',
	'.webmanifest': 'application/manifest+json',
	'.txt': 'text/plain'
};

const CHUNK = 16 * 1024;

export function serveApp(root: string, port: number) {
	const server = http.createServer(async (req, res) => {
		await roundTrip();
		const url = new URL(req.url ?? '/', 'http://x');
		let file = path.join(root, decodeURIComponent(url.pathname));
		const stat = await fs.stat(file).catch(() => undefined);
		if (!stat?.isFile()) file = path.join(root, 'index.html');
		const accepts = String(req.headers['accept-encoding'] ?? '');
		let body = file;
		let encoding: string | undefined;
		for (const [enc, ext] of [['br', '.br'], ['gzip', '.gz']] as const) {
			if (accepts.includes(enc) && (await fs.stat(file + ext).catch(() => undefined))) {
				body = file + ext;
				encoding = enc;
				break;
			}
		}
		const data = await fs.readFile(body);
		const rel = path.relative(root, file);
		res.writeHead(200, {
			'Content-Type': TYPES[path.extname(file)] ?? 'application/octet-stream',
			'Content-Length': data.length,
			...(encoding ? { 'Content-Encoding': encoding, Vary: 'Accept-Encoding' } : {}),
			'Cache-Control': rel.startsWith('_app/immutable/') ? 'private, max-age=31536000, immutable' : 'private, no-cache'
		});
		for (let i = 0; i < data.length; i += CHUNK) await through(res, data.subarray(i, i + CHUNK), 'app');
		res.end();
	});
	server.keepAliveTimeout = 60_000;
	return new Promise<http.Server>((r) => server.listen(port, () => r(server)));
}

export function proxyHomeserver(upstream: string, port: number) {
	const target = new URL(upstream);
	const server = http.createServer(async (req, res) => {
		if (process.env.BENCH_LOG_ABORTS) {
			const t0 = Date.now();
			res.on('close', () => {
				if (!res.writableFinished) console.log(`[proxy] aborted after ${Date.now() - t0} ms at ${new Date().toISOString().slice(17, 23)}: ${req.method} ${req.url?.slice(0, 90)}`);
			});
		}
		const body: Buffer[] = [];
		for await (const c of req) body.push(c as Buffer);
		await roundTrip();
		const up = http.request(
			{ host: target.hostname, port: target.port, method: req.method, path: req.url, headers: { ...req.headers, host: target.host } },
			async (u) => {
				res.writeHead(u.statusCode ?? 502, u.headers);
				for await (const c of u) await through(res, c as Buffer, 'hs');
				res.end();
			}
		);
		up.on('error', () => res.destroy());
		up.end(Buffer.concat(body));
	});
	server.keepAliveTimeout = 60_000;
	return new Promise<http.Server>((r) => server.listen(port, () => r(server)));
}
