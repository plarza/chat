// Seeds the benchmark homeserver with a heavy account: `bench`, in ~200 rooms (DMs, groups and
// eight spaces, one with subspaces), one of them 3,000 messages long with replies, reactions,
// edits, links, code and photos; avatars everywhere, and unreads and mentions waiting.
//
//   bun bench/seed.ts          (once; bench/run.ts reads what it made from bench/.data/seed.json)
//
// The data is the same on every run (a seeded random), so before-and-after compare like for like.

import { mkdirSync, readdirSync, readFileSync, writeFileSync } from 'node:fs';
import { account, pool, server, type Client } from './matrix.ts';

let seed = 42;
const rand = () => ((seed = (seed * 1103515245 + 12345) & 0x7fffffff) / 0x7fffffff);
const pick = <T>(xs: T[]) => xs[Math.floor(rand() * xs.length)];
const int = (lo: number, hi: number) => lo + Math.floor(rand() * (hi - lo + 1));

const NAMES = ['alice', 'bob', 'carol', 'dave', 'erin', 'frank', 'grace', 'heidi', 'ivan', 'judy', 'mallory', 'niaj', 'olivia', 'peggy', 'rupert', 'sybil', 'trent', 'victor', 'walter', 'xena', 'yara', 'zane', 'amir', 'bea', 'cyrus', 'dina', 'eli', 'faye', 'gus', 'hana'];
const WORDS = 'the a to and of it is that for you on we this with be have are not at was so but just like what can if all do get my will up about out one time no how when they there more good know think now its make well see new go way right back want really here also people something should need yeah okay sure maybe tomorrow tonight later lunch coffee deploy build ship release review merge branch bug fix test server client design colour font layout pixel spacing'.split(' ');

function sentence(min = 3, max = 18) {
	const n = int(min, max);
	const w = Array.from({ length: n }, () => pick(WORDS));
	w[0] = w[0][0].toUpperCase() + w[0].slice(1);
	return w.join(' ') + pick(['.', '.', '.', '?', '!', '']);
}

function message(i: number, me: string): Record<string, unknown> {
	const r = rand();
	if (r < 0.04) return { msgtype: 'm.text', body: `Have a look: https://example.com/post/${i} ${sentence()}` };
	if (r < 0.07) {
		const code = `function f${i}(x) {\n  return x * ${i};\n}`;
		return { msgtype: 'm.text', body: '```js\n' + code + '\n```', format: 'org.matrix.custom.html', formatted_body: `<pre><code class="language-js">${code}</code></pre>` };
	}
	if (r < 0.1) {
		const text = sentence();
		return { msgtype: 'm.text', body: `${me}: ${text}`, format: 'org.matrix.custom.html', formatted_body: `<a href="https://matrix.to/#/${me}">bench</a>: ${text}`, 'm.mentions': { user_ids: [me] } };
	}
	if (r < 0.15) return { msgtype: 'm.text', body: `**${sentence(2, 4)}** ${sentence()}`, format: 'org.matrix.custom.html', formatted_body: `<strong>${sentence(2, 4)}</strong> ${sentence()}` };
	if (r < 0.2) return { msgtype: 'm.text', body: `${sentence(20, 60)} ${sentence(20, 60)}` };
	return { msgtype: 'm.text', body: sentence() };
}

const t0 = performance.now();
const log = (s: string) => console.log(`[${((performance.now() - t0) / 1000).toFixed(1)}s] ${s}`);

const me = await account('bench');
const others = await Promise.all(NAMES.map((n) => account(n)));
const everyone = [me, ...others];
log(`${everyone.length} accounts`);

// Photos: avatars and a few images in messages.
const imgDir = new URL('../src/lib/demo/img/', import.meta.url).pathname;
const photos = await Promise.all(
	readdirSync(imgDir)
		.filter((f) => f.endsWith('.png'))
		.map(async (f) => ({ mxc: await me.upload(readFileSync(imgDir + f), 'image/png'), size: readFileSync(imgDir + f).length }))
);
await pool(everyone, 8, (c, i) => c.profile(i === 0 ? 'Bench' : NAMES[i - 1][0].toUpperCase() + NAMES[i - 1].slice(1), i % 4 === 3 ? undefined : photos[i % photos.length].mxc));
log(`${photos.length} photos, profiles set`);

const byId = new Map(everyone.map((c) => [c.userId, c]));
interface Made {
	id: string;
	name: string;
	members: Client[];
	messages: number;
	kind: 'dm' | 'group' | 'space' | 'big';
}
const made: Made[] = [];

async function room(name: string | undefined, members: Client[], opts: { kind: Made['kind']; messages: number; space?: boolean; dm?: boolean; avatar?: string }) {
	const creator = members[0];
	const id = await creator.createRoom({
		name,
		preset: 'private_chat',
		is_direct: opts.dm,
		invite: members.slice(1).map((m) => m.userId),
		creation_content: opts.space ? { type: 'm.space' } : undefined,
		initial_state: opts.avatar ? [{ type: 'm.room.avatar', state_key: '', content: { url: opts.avatar } }] : []
	});
	await pool(members.slice(1), 4, (m) => m.join(id));
	const r: Made = { id, name: name ?? '', members, messages: opts.messages, kind: opts.kind };
	made.push(r);
	return r;
}

// Spaces: eight, each with rooms; the first has two subspaces.
const spaces: Made[] = [];
for (let s = 0; s < 8; s++) {
	const members = [me, ...others.filter(() => rand() < 0.5)];
	spaces.push(await room(`Space ${s + 1}`, members, { kind: 'space', messages: 0, space: true, avatar: photos[(s * 3) % photos.length].mxc }));
}
const children = new Map<string, string[]>();
const addChild = (parent: string, child: string) => children.set(parent, [...(children.get(parent) ?? []), child]);
for (let s = 0; s < 2; s++) {
	const sub = await room(`Subspace ${s + 1}`, spaces[0].members, { kind: 'space', messages: 0, space: true });
	addChild(spaces[0].id, sub.id);
	spaces.push(sub);
}
log(`${spaces.length} spaces`);

// The big room, in the first space.
const big = await room('General', [me, ...others.slice(0, 20)], { kind: 'big', messages: 3000, avatar: photos[1].mxc });
addChild(spaces[0].id, big.id);

const rooms: Made[] = [];
const specs: { name: string; members: Client[]; parent?: string; messages: number; avatar?: string }[] = [];
for (const [s, space] of spaces.entries()) {
	const n = s < 8 ? int(5, 12) : 4;
	for (let i = 0; i < n; i++) {
		const members = [me, ...space.members.slice(1).filter(() => rand() < 0.6)];
		specs.push({ name: `${space.name.toLowerCase().replace(' ', '-')}-${i + 1}`, members, parent: space.id, messages: int(20, 60), avatar: rand() < 0.5 ? pick(photos).mxc : undefined });
	}
}
for (let i = 0; i < 40; i++) specs.push({ name: `Group ${i + 1}`, members: [me, ...others.filter(() => rand() < 0.2)], messages: int(10, 50), avatar: rand() < 0.6 ? pick(photos).mxc : undefined });
await pool(specs, 8, async (spec) => {
	const r = await room(spec.name, spec.members, { kind: 'group', messages: spec.messages, avatar: spec.avatar });
	if (spec.parent) addChild(spec.parent, r.id);
	rooms.push(r);
});
for (const [parent, ids] of children) for (const id of ids) await byId.get(made.find((m) => m.id === parent)!.members[0].userId)!.state(parent, 'm.space.child', id, { via: [server()] });
log(`${rooms.length} rooms`);

// DMs: sixty, started by the other person.
const direct: Record<string, string[]> = {};
const dmSpecs = Array.from({ length: 60 }, (_, i) => ({ other: others[i % others.length], messages: int(5, 80) }));
await pool(dmSpecs, 8, async (spec) => {
	const r = await room(undefined, [spec.other, me], { kind: 'dm', messages: spec.messages, dm: true });
	(direct[spec.other.userId] ??= []).push(r.id);
});
await me.accountData('m.direct', direct);
log(`${dmSpecs.length} DMs`);

// Messages. Each room's history goes in order; rooms go in parallel. The account reads most
// rooms up to a point, so some have unreads waiting.
let sent = 0;
async function fill(r: Made) {
	const ids: string[] = [];
	const reactions = new Set<string>();
	const readAt = rand() < 0.5 ? r.messages : Math.max(0, r.messages - int(1, 15));
	for (let i = 0; i < r.messages; i++) {
		const sender = r.kind === 'dm' ? pick(r.members) : rand() < 0.08 ? me : pick(r.members);
		const x = rand();
		let content: Record<string, unknown>;
		if (ids.length > 5 && x < 0.08) {
			content = { ...message(i, me.userId), 'm.relates_to': { 'm.in_reply_to': { event_id: pick(ids.slice(-30)) } } };
		} else if (r.kind === 'big' && x < 0.09) {
			const p = pick(photos);
			content = { msgtype: 'm.image', body: `photo-${i}.png`, url: p.mxc, info: { mimetype: 'image/png', w: 1200, h: 800, size: p.size } };
		} else content = message(i, me.userId);
		const id = await sender.send(r.id, content);
		ids.push(id);
		sent++;
		if (ids.length > 3 && rand() < 0.06) {
			const who = pick(r.members);
			const event_id = pick(ids.slice(-10));
			const key = pick(['👍', '❤️', '😂', '🎉', '👀']);
			const annotation = JSON.stringify([who.userId, event_id, key]);
			if (!reactions.has(annotation)) {
				await who.send(r.id, { 'm.relates_to': { rel_type: 'm.annotation', event_id, key } }, 'm.reaction');
				reactions.add(annotation);
			}
		}
		if (sender === me && rand() < 0.1) {
			const body = sentence();
			await me.send(r.id, { msgtype: 'm.text', body: `* ${body}`, 'm.new_content': { msgtype: 'm.text', body }, 'm.relates_to': { rel_type: 'm.replace', event_id: id } });
		}
		if (i + 1 === readAt) await me.receipt(r.id, id);
	}
}
const progress = setInterval(() => log(`${sent} messages`), 10_000);
await Promise.all([fill(big), pool([...rooms, ...made.filter((m) => m.kind === 'dm')], 12, fill)]);
clearInterval(progress);
log(`${sent} messages sent`);

mkdirSync(new URL('.data/', import.meta.url), { recursive: true });
writeFileSync(
	new URL('.data/seed.json', import.meta.url),
	JSON.stringify({ user: 'bench', userId: me.userId, big: big.id, rooms: made.filter((m) => m.kind !== 'space').map((m) => ({ id: m.id, name: m.name, kind: m.kind })), others: NAMES }, null, 2)
);
log('done');
