// MPEG transport streams (cameras' .mts, pieces of a broadcast): bytes come in packets of 188, so the samples are put together anew, as an MP4 would have them.
import { Bytes, bytes } from '../bytes.ts';
import { avcC, lc, named, RATES, sequence, track, whole, type Track } from './track.ts';

const WINDOW = 188 * 192 * 128, KINDS: Record<number, string> = { 0x1b: 'avc', 0x24: 'hevc', 0x0f: 'aac', 3: 'mp3', 4: 'mp3' };
interface Stream { t: Track; parts: Uint8Array<ArrayBuffer>[]; made: Blob[]; at: number; held: number; open: Uint8Array[]; pts: number; dts: number; last: number; wraps: number; sps?: Uint8Array; pps?: Uint8Array; rest?: Uint8Array }
/** Where each unit after a start code begins and ends. */
function* units(b: Uint8Array): Generator<[number, number]> {
	let from = -1;
	for (let i = b.indexOf(0); i >= 0 && i + 3 <= b.length; i = b.indexOf(0, i + 1)) {
		if (b[i + 1] || b[i + 2] !== 1) continue;
		if (from >= 0) { let to = i; while (to > from && !b[to - 1]) to--; yield [from, to]; }
		from = i + 3, i += 2;
	}
	if (from >= 0) yield [from, b.length];
}
const joined = (all: Uint8Array[]) => { if (all.length === 1) return all[0]; const out = new Uint8Array(all.reduce((n, p) => n + p.length, 0)); let at = 0; for (const p of all) out.set(p, at), at += p.length; return out; };

export async function ts(file: Blob, told?: (part: number) => void): Promise<Track[] | undefined> {
	const head = await bytes(file, 0, 204 * 4), size = [188, 192, 204].find((n) => [0, 4].some((o) => [0, 1, 2].every((i) => head.u8(o + i * n) === 0x47)));
	if (!size) return;
	const skip = head.u8(0) === 0x47 && head.u8(size) === 0x47 ? 0 : 4, streams = new Map<number, Stream | null>();
	let map = -1;
	for (let from = 0; from + size <= file.size; from += WINDOW / 188 * size) {
		const all = new Uint8Array(await file.slice(from, from + (WINDOW / 188) * size).arrayBuffer());
		told?.(from / file.size);
		for (let p = skip; p + 188 <= all.length; p += size) {
			if (all[p] !== 0x47) continue;
			const pid = ((all[p + 1] & 31) << 8) | all[p + 2], starts = all[p + 1] & 64, how = (all[p + 3] >> 4) & 3, at = p + 4 + (how & 2 ? 1 + all[p + 4] : 0), end = p + 188;
			if (!(how & 1) || at >= end) continue;
			if (pid === 0 || pid === map) {
				const b = new Bytes(all.subarray(at, end)), t = starts ? 1 + b.u8(0) : 0;
				if (!starts) continue;
				if (pid === 0) { for (let i = t + 8; i + 4 <= t + 3 + (b.u16(t + 1) & 4095) - 4; i += 4) if (b.u16(i)) { map = b.u16(i + 2) & 8191; break; } }
				else if (!streams.size) for (let i = t + 12 + (b.u16(t + 10) & 4095), to = t + 3 + (b.u16(t + 1) & 4095) - 4; i + 5 <= to; i += 5 + (b.u16(i + 3) & 4095)) {
					const is = KINDS[b.u8(i)], kind = is === 'avc' || is === 'hevc' ? 'video' : 'audio';
					streams.set(b.u16(i + 1) & 8191, is ? { t: Object.assign(track(kind, file, 90000), { is }), parts: [], made: [], at: 0, held: 0, open: [], pts: 0, dts: 0, last: -1, wraps: 0 } : null);
				}
				continue;
			}
			const s = streams.get(pid);
			if (!s) continue;
			if (starts) {
				close(s);
				const b = new Bytes(all.subarray(at, end)), stamp = (i: number) => (b.u8(i) & 14) * 2 ** 29 + (b.u16(i + 1) >> 1) * 32768 + (b.u16(i + 3) >> 1), has = b.u8(7) >> 6;
				if (b.u32(0) >>> 8 !== 1) continue;
				if (has & 2) s.pts = stamp(9), s.dts = has & 1 ? stamp(14) : s.pts;
				// 33 bits are 26 hours, and may run over at any moment.
				if (s.last >= 0 && s.dts + s.wraps < s.last - 2 ** 32) s.wraps += 2 ** 33;
				if (s.pts < s.dts - 2 ** 32) s.pts += 2 ** 33;
				s.last = s.dts + s.wraps, s.pts += s.wraps, s.dts += s.wraps;
				s.open.push(all.subarray(Math.min(at + 9 + b.u8(8), end), end));
			} else if (s.open.length) s.open.push(all.subarray(at, end));
		}
		for (const s of streams.values()) if (s) s.open = s.open.length ? [joined(s.open).slice()] : [], s.made.push(new Blob(s.parts)), s.parts = [];
	}
	const tracks: Track[] = [];
	for (const s of streams.values()) {
		if (!s) continue;
		close(s);
		const { t } = s, n = t.samples;
		t.store = new Blob([...s.made, ...s.parts]);
		if (!n.count || !t.width && t.kind === 'video') continue;
		if (t.kind === 'video') for (let i = 0; i < n.count; i++) n.lasts[i] = i + 1 < n.count ? n.dts[i + 1] - n.dts[i] : i ? n.lasts[i - 1] : 3000;
		if (s.sps && s.pps && t.is === 'avc') t.settings = avcC(s.sps, s.pps), t.codec = named('avc', new Bytes(t.settings));
		tracks.push(t);
	}
	if (tracks.length) whole(tracks);
	return tracks;
}
function put(s: Stream, b: Uint8Array<ArrayBuffer>, dts: number, pts: number, lasts: number, key: boolean) { s.t.samples.add(s.at, b.length, dts, pts, lasts, key); s.parts.push(b), s.at += b.length; }
/** What was gathered of one is a picture, or a few frames of sound. */
function close(s: Stream) {
	if (!s.open.length) return;
	const b = joined(s.open), { t } = s;
	s.open = [];
	if (t.is === 'avc' || t.is === 'hevc') {
		const all: [number, number][] = [];
		let key = false;
		for (const [from, to] of units(b)) {
			const kind = t.is === 'avc' ? b[from] & 31 : (b[from] >> 1) & 63;
			if (t.is === 'avc') {
				if (kind === 7) { s.sps ??= b.slice(from, to); if (!t.width) { const q = sequence(b.subarray(from, to)); t.width = t.wide = q.width, t.height = q.height; } }
				if (kind === 8) s.pps ??= b.slice(from, to);
				if (kind === 5) key = true;
				if (kind === 9 || kind === 7 || kind === 8 || kind === 12) continue;
			} else if (kind >= 16 && kind <= 21) key = true;
			all.push([from, to]);
		}
		if (!all.length || (!key && !t.samples.count)) return;       // it begins with a whole picture
		if (t.is === 'hevc') { t.width ||= 1920, t.height ||= 1080, t.wide ||= t.width, t.codec = 'hev1.1.6.L153.B0'; return put(s, b.slice(), s.dts, s.pts, 0, key); }   // as it is: Chrome finds its settings in it
		const out = new Uint8Array(all.reduce((n, [from, to]) => n + 4 + to - from, 0)), v = new DataView(out.buffer);
		let at = 0;
		for (const [from, to] of all) v.setUint32(at, to - from), out.set(b.subarray(from, to), at + 4), at += 4 + to - from;
		return put(s, out, s.dts, s.pts, 0, key);
	}
	if (t.is === 'mp3') {
		const hz = [44100, 48000, 32000][(b[2] >> 2) & 3] / (b[1] & 8 ? 1 : 2), each = Math.round(((b[1] & 8 ? 1152 : 576) / hz) * 90000);
		if (!hz) return;
		t.codec = 'mp3', t.rate = hz, t.channels = b[3] >> 6 === 3 ? 1 : 2;
		return put(s, b.slice(), s.pts, s.pts, each, true);
	}
	// ADTS: each frame with a head of its own, which goes. One may run on into the next packet.
	const a = s.rest ? joined([s.rest, b]) : b;
	let i = 0, n = 0;
	const begun = s.rest ? t.samples.dts[t.samples.count - 1] + 1024 : -1;
	for (; i + 7 <= a.length; ) {
		if (a[i] !== 0xff || (a[i + 1] & 0xf6) !== 0xf0) { i++; continue; }
		const size = ((a[i + 3] & 3) << 11) | (a[i + 4] << 3) | (a[i + 5] >> 5), head = a[i + 1] & 1 ? 7 : 9;
		if (size < head) { i++; continue; }
		if (i + size > a.length) break;
		if (!t.settings) t.rate = RATES[(a[i + 2] >> 2) & 15] ?? 48000, t.channels = ((a[i + 2] & 1) << 2) | (a[i + 3] >> 6), t.settings = lc(t.rate, t.channels), t.codec = 'mp4a.40.2', t.scale = t.rate;
		const said = begun >= 0 && !n ? begun : Math.round((s.pts / 90000) * t.rate) + n * 1024, ends = t.samples.count ? t.samples.dts[t.samples.count - 1] + 1024 : said, time = Math.abs(said - ends) < 512 ? ends : said;   // rounded there
		put(s, a.slice(i + head, i + size), time, time, 1024, true), i += size, n++;
	}
	s.rest = i < a.length ? a.slice(i) : undefined;
}
