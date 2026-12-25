// Chats of any length for the demo's homeserver, each message made when it's asked for: words, long
// ones now and then, replies, reactions, photos and edits, spread over five years.
import { ME, ROOMS } from '../src/lib/demo/data.ts';

const WORDS = 'the quick coffee we had yesterday near your place was really good so shall go again on friday if it does not rain okay maybe later tonight then see you there haha what do they think about this one no idea honestly but sounds fun'.split(' ');
const SHAPES = [[1200, 1600], [1600, 1200], [1080, 1920], [1024, 1024], [2048, 1152]];
const STILLS = ROOMS.flatMap((r) => r.lines).filter((l) => l.image).map((l) => l.image!.file);
const BLURS = ['LKO2?U%2Tw=w]~RBVZRi};RPxuwH', 'LEHV6nWB2yk8pyo0adR*.7kCMdnj', 'LGF5]+Yk^6#M@-5c,1J5@[or[Q6.'];
const SPAN = 5 * 365.25 * 86_400_000;
export const FROM = Date.now() - SPAN;

/** The same number every time for an event and a use of it. */
function noise(i: number, k: number) {
	let x = Math.imul(i + 1, 0x9e3779b1) ^ Math.imul(k + 7, 0x85ebca6b);
	x = Math.imul(x ^ (x >>> 15), 0x2c1b3c6d);
	x = Math.imul(x ^ (x >>> 12), 0x297a2d39);
	return ((x ^ (x >>> 15)) >>> 0) / 4294967296;
}

/** The id of event `i` of a chat. */
const name = (room: string, i: number) => '$' + room.slice(1, 9) + '-' + Math.max(0, i);

/** Which event of a long chat an id names, if it's one of its. */
export function numbered(room: string, event: string) {
	const lead = '$' + room.slice(1, 9) + '-';
	return event.startsWith(lead) ? Number(event.slice(lead.length)) : undefined;
}

/** Event `i` of a chat of `length`. */
export function past(room: string, length: number, i: number, id: (who: string) => string, picture: (file: string) => string): any {
	const kind = noise(i, 2);
	const e: any = { event_id: name(room, i), type: 'm.room.message', sender: id(noise(i >> 2, 1) < 0.5 ? 'mira' : ME), origin_server_ts: Math.round(FROM + (i / length) * (SPAN - 600_000)) };
	const back = (n: number) => name(room, i - 1 - Math.floor(noise(i, 3) * n));
	const words = (n: number) => Array.from({ length: n }, (_, k) => WORDS[Math.floor(noise(i, 10 + k) * WORDS.length)]).join(' ');
	const body = i.toLocaleString('en') + ' ' + words(noise(i, 4) < 0.03 ? 60 + Math.floor(noise(i, 5) * 200) : 1 + Math.floor(noise(i, 5) * 16));
	if (kind < 0.1) return { ...e, type: 'm.reaction', content: { 'm.relates_to': { rel_type: 'm.annotation', event_id: back(6), key: ['👍', '😂', '❤️', '🔥'][Math.floor(noise(i, 6) * 4)] } } };
	if (kind < 0.16) return { ...e, content: { msgtype: 'm.text', body, 'm.relates_to': { 'm.in_reply_to': { event_id: back(64) } } } };
	if (kind < 0.19) {
		const [w, h] = SHAPES[Math.floor(noise(i, 7) * SHAPES.length)];
		return { ...e, content: { msgtype: 'm.image', body: 'IMG_2044.png', url: picture(STILLS[Math.floor(noise(i, 8) * STILLS.length)]), info: { mimetype: 'image/png', w, h, size: 400_000, 'xyz.amorgan.blurhash': BLURS[i % BLURS.length] } } };
	}
	if (kind < 0.2) return { ...e, content: { msgtype: 'm.text', body: '* ' + body, 'm.new_content': { msgtype: 'm.text', body: body + ' (fixed)' }, 'm.relates_to': { rel_type: 'm.replace', event_id: back(4) } } };
	return { ...e, content: { msgtype: 'm.text', body } };
}
