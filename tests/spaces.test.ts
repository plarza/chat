// A space's rooms, end to end: the app against matrix.aza.network's homeserver (vmhs, run on
// azalab-1 by tests/homeserver.ts), in Chrome.
//
//   bun test tests/spaces.test.ts      (needs ssh to azalab-1, and Chrome or Playwright's Chromium)
//
// A room you're in is added to a space from the space, moved to another from the room's menu (out
// of the first), and removed from it; the space's m.space.child and the room's m.space.parent say so.
// Someone is invited to a space from its menu.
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

/** The state event's content, or undefined when there's none. */
async function state(roomId: string, type: string, key: string): Promise<Record<string, unknown> | undefined> {
	return me.call('GET', `/_matrix/client/v3/rooms/${encodeURIComponent(roomId)}/state/${type}/${encodeURIComponent(key)}`).catch(() => undefined);
}
/** Whether `space` lists `room` (a removed child's content is `{}`). */
const lists = async (space: string, room: string) => !!((await state(space, 'm.space.child', room))?.via as string[] | undefined)?.length;
const until = async (check: () => Promise<boolean>) => {
	for (let i = 0; i < 50 && !(await check()); i++) await Bun.sleep(200);
	return check();
};
/** Fails on an error toast rather than waiting out the timeout. */
async function expectToast(text: string) {
	const error = page.getByRole('alert');
	const done = page.getByRole('status').filter({ hasText: text });
	await Promise.race([
		done.waitFor({ timeout: 15_000 }),
		error.waitFor({ timeout: 15_000 }).then(async () => {
			throw new Error(`error toast: ${await error.innerText()}`);
		})
	]);
}
const row = (text: string) => page.locator('aside li button.row', { hasText: text }).first();

test('signs in', async () => {
	await page.goto(APP);
	await page.click('button:has-text("Continue")');
	await page.fill('input[autocomplete=username]', 'tester');
	await page.fill('input[autocomplete=current-password]', 'bench-password');
	await page.press('input[autocomplete=current-password]', 'Enter');
	await row('Lounge').waitFor({ timeout: 60_000 });
}, 120_000);

test('an empty space adds a room you are in', async () => {
	await page.getByRole('button', { name: 'Alpha', exact: true }).click();
	await page.getByRole('button', { name: 'Add existing room' }).click();
	await page.locator('dialog button', { hasText: 'Lounge' }).click();
	await expectToast('Added Lounge to Alpha');
	expect(await until(() => lists(alpha, lounge))).toBe(true);
	expect((await state(lounge, 'm.space.parent', alpha))?.via).toBeTruthy();
	await row('Lounge').waitFor({ timeout: 15_000 });
}, 60_000);

test("a room's menu moves it to another space, out of the one it was in", async () => {
	await row('Lounge').click({ button: 'right' });
	await page.getByRole('menuitem', { name: 'Move to space' }).click();
	await page.locator('dialog button', { hasText: 'Beta' }).click();
	await expectToast('Moved to Beta');
	expect(await until(() => lists(beta, lounge))).toBe(true);
	expect(await lists(alpha, lounge)).toBe(false);
	expect((await state(lounge, 'm.space.parent', beta))?.via).toBeTruthy();
	expect((await state(lounge, 'm.space.parent', alpha))?.via).toBeFalsy();
}, 60_000);

test("a room's menu removes it from its space", async () => {
	await page.getByRole('button', { name: 'Beta', exact: true }).click();
	await row('Lounge').click({ button: 'right' });
	await page.getByRole('menuitem', { name: 'Remove from Beta' }).click();
	await expectToast('Removed from Beta');
	expect(await until(async () => !(await lists(beta, lounge)))).toBe(true);
}, 60_000);

test("a space's menu invites someone to it", async () => {
	await page.getByRole('button', { name: 'Alpha', exact: true }).click({ button: 'right' });
	await page.getByRole('menuitem', { name: 'Invite people' }).click();
	await page.locator('dialog input').fill(friend);
	await page.locator('dialog li button', { hasText: friend }).first().click();
	await page.locator('dialog').getByRole('button', { name: 'Invite', exact: true }).click();
	expect(await until(async () => (await state(alpha, 'm.room.member', friend))?.membership === 'invite')).toBe(true);
}, 60_000);
