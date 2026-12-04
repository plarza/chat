// The tour's world: a fresh homeserver (matrix.aza.network's own vmhs, on azalab-1:
// tests/homeserver.ts), seeded with the demo's world (bench/showcase.ts) and then with the states
// the demo's world doesn't reach: a name too long for its row, a hundred and fifty unread, a photo
// and a sticker pinned, a file, a deleted message, a message no key opens, eight kinds of reaction,
// a chat with nothing in it, a space you're invited to, a low-priority and a pinned chat, custom
// emoji, and a message everyone has read.
//
// It's seeded once and saved, and each pass of the tour gets a copy of its own: opening a chat
// reads it, so a pass that came after another would find its unread counts gone.
//
//   bun tests/tour/world.ts     (seeds it and runs a copy, printing where, until interrupted)
//
// Sign in as `jules`, with the password in bench/matrix.ts.

import { readFileSync } from 'node:fs';
import { appservice, AS_TOKEN } from '../../bench/matrix.ts';
import { removeHomeservers, saveWorld, startHomeserver, stopHomeserver } from '../homeserver.ts';

const SEEDING = 'chat-tour-seeding';
const WORLD = 'chat-tour-world';
const copies: string[] = [];
export const USER = 'jules';
export const SERVER = 'example.org';
const AS = AS_TOKEN;
const root = new URL('../../', import.meta.url).pathname;
const img = `${root}src/lib/demo/img/`;

/** Seeds the world once, and saves it to copy. */
export async function seedWorld() {
	const hs = await startHomeserver(SEEDING, { serverName: SERVER, registrationToken: 'showcase', appservice: appservice(SERVER) });
	try {
		const seedEnv = { ...process.env, BENCH_HS: hs, BENCH_SERVER_NAME: SERVER, BENCH_REGISTRATION_TOKEN: 'showcase' };
		const showcase = Bun.spawn(['bun', `${root}bench/showcase.ts`], { env: seedEnv, stdout: 'pipe', stderr: 'pipe' });
		if ((await showcase.exited) !== 0) throw new Error(`showcase seeding failed: ${await new Response(showcase.stderr).text()}`);
		await edges(hs);
	} catch (e) {
		await removeHomeservers([SEEDING]);
		throw e;
	}
	// Stopped first, so the database is written out whole.
	await stopHomeserver(SEEDING);
	await saveWorld(SEEDING, WORLD);
}

/** A copy of the seeded world of its own; returns its URL. */
export async function copyWorld(): Promise<string> {
	const name = `chat-tour-${process.pid}-${copies.length}`;
	copies.push(name);
	return startHomeserver(name, { from: WORLD });
}

/** Stops the copies this process made, and deletes them. */
export async function stopWorlds() {
	await removeHomeservers(copies.splice(0));
}

/** What the demo's world doesn't have. */
async function edges(hs: string) {
	const id = (w: string) => `@${w}:${SERVER}`;
	let txn = 0;
	async function as<T = any>(who: string, method: string, path: string, body?: unknown, raw?: { data: Uint8Array; type: string }): Promise<T> {
		const url = `${hs}${path}${path.includes('?') ? '&' : '?'}user_id=${encodeURIComponent(id(who))}`;
		const res = await fetch(url, { method, headers: { Authorization: `Bearer ${AS}`, 'Content-Type': raw?.type ?? 'application/json' }, body: raw ? raw.data : body === undefined ? undefined : JSON.stringify(body) });
		const json = (await res.json().catch(() => ({}))) as T;
		if (!res.ok) throw new Error(`${method} ${path} as ${who}: ${res.status} ${JSON.stringify(json)}`);
		return json;
	}
	const room = (r: string) => encodeURIComponent(r);
	const send = (who: string, r: string, content: unknown, type = 'm.room.message') => as<{ event_id: string }>(who, 'PUT', `/_matrix/client/v3/rooms/${room(r)}/send/${type}/t${txn++}`, content).then((x) => x.event_id);
	const state = (who: string, r: string, type: string, content: unknown, key = '') => as(who, 'PUT', `/_matrix/client/v3/rooms/${room(r)}/state/${type}/${encodeURIComponent(key)}`, content);
	const create = (who: string, opts: Record<string, unknown>) => as<{ room_id: string }>(who, 'POST', '/_matrix/client/v3/createRoom', opts).then((x) => x.room_id);
	const join = (who: string, r: string) => as(who, 'POST', `/_matrix/client/v3/join/${room(r)}`, {});
	const upload = (file: string, type = 'image/png') => as<{ content_uri: string }>(USER, 'POST', '/_matrix/media/v3/upload', undefined, { data: readFileSync(file), type }).then((x) => x.content_uri);
	const receipt = (who: string, r: string, ev: string) => as(who, 'POST', `/_matrix/client/v3/rooms/${room(r)}/receipt/m.read/${encodeURIComponent(ev)}`, {});
	const tag = (r: string, t: string) => as(USER, 'PUT', `/_matrix/client/v3/user/${encodeURIComponent(id(USER))}/rooms/${room(r)}/tags/${t}`, {});
	const register = (w: string) => as('showcase', 'POST', '/_matrix/client/v3/register', { type: 'm.login.application_service', username: w }).catch((e) => { if (!String(e).includes('M_USER_IN_USE')) throw e; });
	const joined = await as<{ joined_rooms: string[] }>(USER, 'GET', '/_matrix/client/v3/joined_rooms');
	const named = new Map<string, string>();
	for (const r of joined.joined_rooms) {
		const n = await as<{ name?: string }>(USER, 'GET', `/_matrix/client/v3/rooms/${room(r)}/state/m.room.name/`).catch(() => ({}) as { name?: string });
		if (n.name) named.set(n.name, r);
	}
	const events = async (r: string, n = 50) =>
		(await as<{ chunk: { event_id: string; type: string; sender: string; content: Record<string, any> }[] }>(USER, 'GET', `/_matrix/client/v3/rooms/${room(r)}/messages?dir=b&limit=${n}`)).chunk.reverse();
	const photo = (file: string) => upload(img + file);

	// Photos pinned with the words: #general's two pictures and Nadia's reply.
	const general = named.get('general')!;
	const shown = (await events(general)).filter((e) => e.type === 'm.room.message' && !e.content['m.relates_to']?.rel_type);
	await state('nadia', general, 'm.room.pinned_events', { pinned: [shown[0].event_id, shown[1].event_id, shown[3].event_id] });

	// No one typing: the dots move for as long as they show, and the tour (XCUITest) waits for the
	// app to be still before every step.
	await as('dex', 'PUT', `/_matrix/client/v3/rooms/${room(named.get('paradoxes')!)}/typing/${encodeURIComponent(id('dex'))}`, { typing: false });

	// A banner on Jules's profile: their picture sits over its edge in Settings.
	await as(USER, 'PUT', `/_matrix/client/v3/profile/${encodeURIComponent(id(USER))}/chat.commet.profile_banner`, { 'chat.commet.profile_banner': await photo('cosmology.png') });

	// Pinned to the top, and kept to the bottom.
	await tag(named.get('paradoxes')!, 'm.favourite');
	await tag(named.get('cosmology')!, 'm.lowpriority');

	// Everyone has read Jules's last word in #paradoxes, so it has a row of faces.
	const paradoxes = named.get('paradoxes')!;
	const mine = (await events(paradoxes)).filter((e) => e.type === 'm.room.message' && e.sender === id(USER)).at(-1)!;
	for (const w of ['mira', 'tobi', 'val', 'nadia', 'dex', 'oskar', 'fern', 'kai']) await receipt(w, paradoxes, mine.event_id);

	// Custom emoji: a pack of Jules's own, and one in #paradoxes, used in a message.
	// "campfire" is found by a search for "fire", ahead of the built-in emoji.
	const emoji: Record<string, string> = { mandelbrot: await photo('mandelbrot.png'), lorenz: await photo('lorenz.png'), fern: await photo('fern.png'), campfire: await photo('cosmology.png') };
	await as(USER, 'PUT', `/_matrix/client/v3/user/${encodeURIComponent(id(USER))}/account_data/im.ponies.user_emotes`, { pack: { display_name: 'Mine' }, images: Object.fromEntries(Object.entries(emoji).map(([k, url]) => [k, { url }])) });
	await state('nadia', paradoxes, 'im.ponies.room_emotes', { pack: { display_name: 'Paradoxes' }, images: { box: { url: await photo('category.png') } } });
	await send('fern', paradoxes, { msgtype: 'm.text', body: ':box: one box, final answer', format: 'org.matrix.custom.html', formatted_body: `<img data-mx-emoticon src="${await photo('category.png')}" alt=":box:" title=":box:" height="32"> one box, final answer` });
	// A reply in a thread, newer than anything Jules has read: the chat is unread by it alone, and
	// reading the chat reads it.
	const hinge = (await events(paradoxes)).find((e) => e.type === 'm.room.message' && String(e.content.body).startsWith('It all hinges'))!;
	await send('val', paradoxes, { msgtype: 'm.text', body: 'and Lewis would say the simulation is you anyway', 'm.relates_to': { rel_type: 'm.thread', event_id: hinge.event_id, is_falling_back: true, 'm.in_reply_to': { event_id: hinge.event_id } } });

	// A DM with someone whose name is too long for anything, with no picture, and every kind of message.
	await register('bartholomew');
	await as('bartholomew', 'PUT', `/_matrix/client/v3/profile/${encodeURIComponent(id('bartholomew'))}/displayname`, { displayname: 'Bartholomew Featherstonehaugh-Worthington III' });
	const dm = await create('bartholomew', { preset: 'trusted_private_chat', is_direct: true, invite: [id(USER)] });
	await join(USER, dm);
	const direct = await as<Record<string, string[]>>(USER, 'GET', `/_matrix/client/v3/user/${encodeURIComponent(id(USER))}/account_data/m.direct`);
	await as(USER, 'PUT', `/_matrix/client/v3/user/${encodeURIComponent(id(USER))}/account_data/m.direct`, { ...direct, [id('bartholomew')]: [dm] });
	const notes = await upload(`${root}README.md`, 'text/markdown');
	const long = 'I have been thinking about the ship of Theseus again, and I keep coming back to the same place. '.repeat(3) +
		'\n\nIf you replace every plank one at a time, and someone else builds a second ship from the old planks, which one is the ship? Hobbes thought both answers were embarrassing, and I think he was right, and I think that is the interesting part.' +
		'\n\nAnyway: is the reading group still on for Thursday, and should I bring anything?';
	await send('bartholomew', dm, { msgtype: 'm.text', body: long });
	await send('bartholomew', dm, { msgtype: 'm.file', body: 'reading-notes.md', filename: 'reading-notes.md', url: notes, info: { mimetype: 'text/markdown', size: readFileSync(`${root}README.md`).length } });
	await send('bartholomew', dm, { msgtype: 'm.text', body: '```\nfor plank in ship:\n    plank = Plank()\n```', format: 'org.matrix.custom.html', formatted_body: '<pre><code>for plank in ship:\n    plank = Plank()\n</code></pre>' });
	const gone = await send('bartholomew', dm, { msgtype: 'm.text', body: 'never mind' });
	await as('bartholomew', 'PUT', `/_matrix/client/v3/rooms/${room(dm)}/redact/${encodeURIComponent(gone)}/t${txn++}`, {});
	await send('bartholomew', dm, { body: 'a fern', url: await photo('fern.png'), info: { mimetype: 'image/png', w: 256, h: 256 } }, 'm.sticker');
	const reacted = await send(USER, dm, { msgtype: 'm.text', body: 'Still on. Bring the planks.' });
	for (const key of ['😂', '🪵', '⛵', '🤔', '👍', '❤️', '🎉', '👀']) await send('bartholomew', dm, { 'm.relates_to': { rel_type: 'm.annotation', event_id: reacted, key } }, 'm.reaction');
	await receipt('bartholomew', dm, reacted);
	await receipt(USER, dm, reacted);

	// A chat whose name is longer than its row, a hundred and fifty messages behind.
	const committee = await create('nadia', { preset: 'public_chat', name: 'The committee for naming things that are very hard to name, and its subcommittees', topic: 'Minutes, motions, and what to call the minutes' });
	for (const w of [USER, 'mira', 'tobi', 'dex']) await join(w, committee);
	const first = await send('nadia', committee, { msgtype: 'm.text', body: 'Motion to call the minutes "the minutes". Seconded?' });
	await as(USER, 'POST', `/_matrix/client/v3/rooms/${room(committee)}/read_markers`, { 'm.fully_read': first, 'm.read': first });
	const people = ['nadia', 'mira', 'tobi', 'dex'];
	for (let i = 0; i < 150; i++) await send(people[i % people.length], committee, { msgtype: 'm.text', body: `Point of order ${i + 1}: ${['seconded', 'objection', 'can we table this', 'all in favour', 'the chair recognises the chair'][i % 5]}.` });

	// A chat with nothing in it yet, and one whose only message no key opens.
	await create(USER, { preset: 'private_chat', name: 'quiet-room' });
	const secrets = await create('val', { preset: 'private_chat', name: 'secrets', invite: [id(USER)], initial_state: [{ type: 'm.room.encryption', state_key: '', content: { algorithm: 'm.megolm.v1.aes-sha2' } }] });
	await join(USER, secrets);
	await send('val', secrets, { algorithm: 'm.megolm.v1.aes-sha2', ciphertext: 'AwgAEnB', device_id: 'VALPHONE', sender_key: 'Xx2bJWh6Qn1yPLuhNTk7J0Q5CPVd8f3Xn7b5ah5H3Yc', session_id: 'nosuchsession0000000000000000000000000000000' }, 'm.room.encrypted');

	// A space you're invited to.
	const shelf = await create('mira', { preset: 'private_chat', name: 'Bookshelf', topic: 'What we read next', creation_content: { type: 'm.space' }, initial_state: [{ type: 'm.room.avatar', state_key: '', content: { url: await photo('reading.png') } }] });
	await as('mira', 'POST', `/_matrix/client/v3/rooms/${room(shelf)}/invite`, { user_id: id(USER) });
}

if (import.meta.main) {
	await seedWorld();
	console.log(await copyWorld());
	process.on('SIGINT', () => void stopWorlds().then(() => process.exit(0)));
}
