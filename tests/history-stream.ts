// `network.aza.history` as a homeserver answers it (vmhs-api/src/routes/rooms/history.rs), made of
// `/messages` of the one behind it, and everything that can go wrong with it: a chat that failed,
// one whose older half only other servers have, too many streams, a server that's starting, and a
// connection cut anywhere. For the engine by itself and for the web app.
import { constants, createZstdCompress } from 'node:zlib';
import { proxyLink } from './engine-driver';

export const PATH = '/_matrix/client/unstable/network.aza.history';
const PART = 64;

/** What goes wrong with one request: nothing, a status, a chat that fails, a gap after so many parts, or a cut at this share of its bytes. */
export type Fault = { status?: number; failed?: boolean; elsewhere?: number; cut?: number } | undefined;

interface Page { start: string; end?: string; chunk: unknown[]; state?: unknown[] }

const OPEN = { 'access-control-allow-origin': '*' };

/** The bytes of one compressed frame, flushed after each line as the server does. */
async function packed(lines: unknown[]) {
	const z = createZstdCompress(), out: Uint8Array[] = [];
	z.on('data', (d: Uint8Array) => out.push(d));
	for (const line of lines) {
		z.write(`${JSON.stringify(line)}\n`);
		await new Promise<void>((ok) => z.flush(constants.ZSTD_e_flush, ok));
	}
	await new Promise<void>((ok) => { z.on('end', ok); z.end(); });
	return Buffer.concat(out);
}

/** A homeserver with that endpoint before `hs`. `faults` are had one after the other, a request each. */
export function streaming(hs: string, faults: Fault[]) {
	/** What was asked for: the stream's answers, and `/messages` from where. */
	const log = { streams: [] as string[], messages: [] as string[] };
	const link = proxyLink(hs, 0, async (url, _forward, req) => {
		if (url.pathname.endsWith('/messages')) log.messages.push(url.searchParams.get('from') ?? '');
		// A browser asks first whether it may ask.
		if (url.pathname !== PATH || req.method !== 'POST') return undefined;
		const fault = faults.shift();
		if (fault?.status) {
			log.streams.push(String(fault.status));
			return Response.json({ errcode: 'M_LIMIT_EXCEEDED', error: 'Too many', retry_after_ms: 2000 }, { status: fault.status, headers: OPEN });
		}
		const { rooms } = (await req.json()) as { rooms: { id: string; from?: string }[] };
		const [counts, newest, rest]: [unknown[], unknown[], unknown[]] = [[], [], []];
		const authorization = req.headers.get('authorization')!;
		for (const [room, asked] of rooms.entries()) {
			if (fault?.failed) { counts.push({ room, failed: true }); continue; }
			let [from, n] = [asked.from, 0], count = 0;
			for (;;) {
				const res = await fetch(`${hs}/_matrix/client/v3/rooms/${encodeURIComponent(asked.id)}/messages?dir=b&limit=${PART}${from ? `&from=${from}` : ''}`, { headers: { authorization } });
				if (!res.ok) { counts.push({ room, refused: true }); break; }
				const page = (await res.json()) as Page;
				const ends = fault?.elsewhere !== undefined && ++n >= fault.elsewhere && page.end;
				count += page.chunk.length;
				(from === asked.from ? newest : rest).push({ room, from: from ?? page.start, ...(page.end ? { next: page.end } : {}), ...(ends ? { elsewhere: true } : {}), events: page.chunk });
				if (!page.end || ends) { counts.push({ room, count }); break; }
				from = page.end;
			}
		}
		const all = await packed([...counts, ...newest, ...rest]);
		log.streams.push(fault ? JSON.stringify(fault) : 'whole');
		if (process.env.SAY) console.log(JSON.stringify(rooms), [...counts, ...newest, ...rest].map((l: any) => `${l.room} ${l.count ?? ''} ${l.from ?? ''} -> ${l.next ?? ''} (${l.events?.length ?? ''})`));
		const headers = { ...OPEN, 'content-type': 'application/zstd' };
		if (fault?.cut === undefined) return new Response(all, { headers });
		const cut = all.subarray(0, Math.floor(all.length * fault.cut));
		// Chunked, and ended in the middle: what a lost connection looks like behind a proxy.
		return new Response(new ReadableStream({ start: (c) => { if (cut.length) c.enqueue(cut); c.close(); } }), { headers });
	});
	return { ...link, log };
}
