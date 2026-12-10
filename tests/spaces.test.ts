// Spaces, end to end: the app against a homeserver of its own (vmhs, by tests/homeserver.ts), in
// Chrome.
//
//   bun test tests/spaces.test.ts      (needs ssh to azalab-1, or CHAT_TEST_HOST=local; and Chrome or Playwright's Chromium)
//
// A room you're in is added to an empty space from the space; moved to another space from the
// room's menu, out of the first; and removed from that one. The spaces' m.space.child and the
// room's m.space.parent say so each time. Someone is invited to a space from its menu.
//
// Every step waits for what it acts on to be there, and for each dialog to be gone before the next.
import { afterAll, beforeAll, expect, test } from 'bun:test';
import { removeHomeservers, startHomeserver } from './homeserver';
import { page, serve } from './support';

const PORT = 5396;
const APP = `http://localhost:${PORT}/`;
const name = `chat-test-spaces-${process.pid}`;

let HS = '';
let me: Awaited<ReturnType<typeof import('../bench/matrix.ts').account>>;
let alpha = '';
let beta = '';
let lounge = '';
let friend = '';

beforeAll(async () => {
	HS = await startHomeserver(name, { serverName: 'test.local', registrationToken: 'bench' });
	process.env.BENCH_HS = HS;
	process.env.BENCH_SERVER_NAME = 'test.local';
	const { account } = await import('../bench/matrix.ts');
	me = await account('tester');
	alpha = await me.createRoom({ name: 'Alpha', creation_content: { type: 'm.space' } });
	beta = await me.createRoom({ name: 'Beta', creation_content: { type: 'm.space' } });
	lounge = await me.createRoom({ name: 'Lounge' });
	friend = (await account('friend')).userId;
}, 600_000);
serve(PORT, () => ({ VITE_HOMESERVER: HS }));

afterAll(() => removeHomeservers([name]));

/** A state event's content; undefined when there's none. */
async function state(roomId: string, type: string, key: string): Promise<Record<string, unknown> | undefined> {
	return me.call('GET', `/_matrix/client/v3/rooms/${encodeURIComponent(roomId)}/state/${type}/${encodeURIComponent(key)}`).catch(() => undefined);
}

/** What the server says: which spaces list the room as a child, and which the room names as a parent. */
async function where(room: string) {
	const listed = async (space: string) => !!((await state(space, 'm.space.child', room))?.via as string[] | undefined)?.length;
	const parent = async (space: string) => !!((await state(room, 'm.space.parent', space))?.via as string[] | undefined)?.length;
	return { children: { alpha: await listed(alpha), beta: await listed(beta) }, parents: { alpha: await parent(alpha), beta: await parent(beta) } };
}

/** Waits until the server says `want` (its writes land a moment after the app's toast). */
async function serverSays(room: string, want: Awaited<ReturnType<typeof where>>) {
	const until = Date.now() + 15_000;
	let now = await where(room);
	while (JSON.stringify(now) !== JSON.stringify(want) && Date.now() < until) {
		await page.waitForTimeout(200);
		now = await where(room);
	}
	expect(now).toEqual(want);
}

/** A toast saying `text`; fails at once on an error toast. */
async function toast(text: string) {
	const error = page.getByRole('alert');
	await Promise.race([
		page.getByRole('status').filter({ hasText: text }).waitFor({ timeout: 15_000 }),
		error.waitFor({ timeout: 15_000 }).then(async () => {
			throw new Error(`error toast: ${await error.innerText()}`);
		})
	]);
}

/** Every dialog closed and gone, its exit included. */
const noDialog = () => page.locator('dialog').first().waitFor({ state: 'detached', timeout: 15_000 });
/** A space in the rail. */
const space = (label: string) => page.locator(`button.tile[aria-label="${label}"]`);
/** A room in the list. */
const room = (text: string) => page.locator('aside li button.row', { hasText: text }).first();
/** A row in the open dialog. */
const choice = (text: string) => page.locator('dialog[open] button', { hasText: text }).first();

test('signs in', async () => {
	await page.goto(APP);
	await page.click('button:has-text("Continue")');
	await page.fill('input[autocomplete=username]', 'tester');
	await page.fill('input[autocomplete=current-password]', 'bench-password');
	await page.press('input[autocomplete=current-password]', 'Enter');
	await room('Lounge').waitFor({ timeout: 60_000 });
	await space('Alpha').waitFor();
	await space('Beta').waitFor();
}, 120_000);

test('an empty space adds a room you are in', async () => {
	await space('Alpha').click();
	await page.getByRole('button', { name: 'Add existing room' }).click();
	await choice('Lounge').click();
	await toast('Added Lounge to Alpha');
	await noDialog();
	await room('Lounge').waitFor();
	await serverSays(lounge, { children: { alpha: true, beta: false }, parents: { alpha: true, beta: false } });
}, 60_000);

test("a room's menu moves it to another space, out of the one it was in", async () => {
	await room('Lounge').click({ button: 'right' });
	await page.getByRole('menuitem', { name: 'Move to space' }).click();
	// It's in Alpha now: that row says so.
	await expect(choice('Alpha').getAttribute('aria-pressed')).resolves.toBe('true');
	await choice('Beta').click();
	await toast('Moved to Beta');
	await noDialog();
	await serverSays(lounge, { children: { alpha: false, beta: true }, parents: { alpha: false, beta: true } });
}, 60_000);

test("a room's menu removes it from its space", async () => {
	await space('Beta').click();
	await room('Lounge').click({ button: 'right' });
	await page.getByRole('menuitem', { name: 'Remove from Beta' }).click();
	await toast('Removed from Beta');
	await serverSays(lounge, { children: { alpha: false, beta: false }, parents: { alpha: false, beta: false } });
}, 60_000);

test("a space's menu invites someone to it", async () => {
	await space('Alpha').click({ button: 'right' });
	await page.getByRole('menuitem', { name: 'Invite people' }).click();
	await page.locator('dialog[open] input').fill(friend);
	await choice(friend).click();
	await page.locator('dialog[open]').getByRole('button', { name: 'Invite', exact: true }).click();
	const until = Date.now() + 15_000;
	let membership: unknown;
	while ((membership = (await state(alpha, 'm.room.member', friend))?.membership) !== 'invite' && Date.now() < until) await page.waitForTimeout(200);
	expect(membership).toBe('invite');
	await noDialog();
}, 60_000);
