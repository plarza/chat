// A busy group chat stays in the server's order: others post in bursts while this device sends,
// the chat is opened and closed, and the history reader reads in the background. The engine as
// the iPhone runs it (native, sdk/examples/driver.rs) against vmhs (tests/homeserver.ts).
//
//   bun test tests/order.test.ts      (needs ssh to azalab-1, or CHAT_TEST_HOST=local; and Rust)
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { buildDriver, Engine, removeStores } from './engine-driver';
import { applyTimeline, type TEvent, type TimelineEvent, type TimelineState } from '../src/lib/protocol.ts';
import { removeHomeservers, startHomeserver } from './homeserver';
import type { Client } from '../bench/matrix.ts';

const name = `chat-test-order-${process.pid}`;
const PASSWORD = 'bench-password';

let HS = '';
const engines: Engine[] = [];

beforeAll(async () => {
	const built = buildDriver();
	HS = await startHomeserver(name, { serverName: 'test.local', registrationToken: 'bench' });
	await built;
	process.env.BENCH_HS = HS;
	process.env.BENCH_SERVER_NAME = 'test.local';
}, 900_000);

afterAll(async () => {
	for (const e of engines) e.stop();
	await removeHomeservers([name]);
	removeStores();
});

/** Every message body in a room, in the server's order. */
async function serverOrder(c: Client, room: string) {
	const out: string[] = [];
	let from: string | undefined;
	for (;;) {
		const page = await c.call('GET', `/_matrix/client/v3/rooms/${encodeURIComponent(room)}/messages?dir=b&limit=500${from ? `&from=${encodeURIComponent(from)}` : ''}`);
		for (const e of page.chunk) if (e.type === 'm.room.message') out.push(e.content.body);
		if (!page.end || page.chunk.length === 0) break;
		from = page.end;
	}
	return out.reverse();
}

function timelineOf(e: Engine, topic: string): TimelineState {
	let s: TimelineState | undefined;
	for (const x of e.events) {
		if (x.ev !== topic) continue;
		const t = x.data as TimelineEvent;
		if (t.kind !== 'snapshot' && t.kind !== 'diff') continue;
		const next = applyTimeline(s, t);
		if (next === 'stale') throw new Error(`a diff on ${topic} that doesn't follow on from version ${s?.v}`);
		s = next;
	}
	if (!s) throw new Error(`no timeline on ${topic}`);
	return s;
}

/** The text messages in `s`, oldest first. */
const said = (s: TimelineState) => s.items.flatMap((i) => (i.kind === 'event' && i.content.type === 'text' ? [i.content.body] : []));
const pause = (ms: number) => new Promise((r) => setTimeout(r, ms));

test('a busy group chat shows in the order the server has it, sent here or anywhere, open or closed', async () => {
	const { account } = await import('../bench/matrix.ts');
	const [me, jakob, merlin] = [await account('aiden'), await account('jakob'), await account('merlin')];
	const group = await jakob.createRoom({ name: 'Group', invite: [me.userId, merlin.userId] });
	await me.join(group);
	await merlin.join(group);
	// Other chats with long histories, so the history reader is busy throughout.
	for (const n of [0, 1]) {
		const other = await jakob.createRoom({ name: `Other ${n}`, invite: [me.userId] });
		await me.join(other);
		for (let i = 0; i < 700; i++) await jakob.send(other, { msgtype: 'm.text', body: `other ${n} ${i}` });
	}
	for (let i = 0; i < 200; i++) await (i % 3 ? jakob : merlin).send(group, { msgtype: 'm.text', body: `earlier ${i}` });

	const e = new Engine();
	engines.push(e);
	await e.signIn(HS, 'aiden', PASSWORD);
	await e.until('rooms', 'earlier 199', 60_000);
	const topic = `timeline:${group}`;
	let n = 0;
	const body = (who: string) => `${who} ${n++}`;
	// Everyone at once: jakob one at a time, merlin in bursts, this device in between.
	const talk = async (rounds: number) => {
		const all: Promise<unknown>[] = [];
		for (let r = 0; r < rounds; r++) {
			all.push(jakob.send(group, { msgtype: 'm.text', body: body('jakob') }));
			if (r % 4 === 0) for (let k = 0; k < 3; k++) all.push(merlin.send(group, { msgtype: 'm.text', body: body('merlin') }));
			all.push(e.call('send', { roomId: group, body: body('me') }));
			await pause(Math.random() * 300);
		}
		await Promise.all(all);
	};
	await e.run('subscribe', topic);
	await talk(30);
	// Closed: more than the list's timeline brings arrives between syncs.
	await e.run('unsubscribe', topic);
	await talk(20);
	await e.run('subscribe', topic);
	await talk(30);
	const last = body('jakob');
	await jakob.send(group, { msgtype: 'm.text', body: last });
	await e.until(topic, `"${last}"`, 60_000);
	await pause(20_000);
	// Back to the start, as scrolling does: what it answers is whether it's there.
	let start = false;
	for (let k = 0; k < 40 && !start; k++) start = await e.call('paginate', { roomId: group, count: 100 });
	expect(start).toBe(true);
	const server = await serverOrder(jakob, group);
	const shown = said(timelineOf(e, topic));
	expect(shown.length).toBe(new Set(shown).size);
	expect(shown).toEqual(server);
}, 1_800_000);
