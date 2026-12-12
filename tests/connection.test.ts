import { expect, test } from 'bun:test';
import { Connection } from '../src/lib/client/connection.ts';
import type { ToWorker } from '../src/lib/protocol.ts';

function fixture() {
	const link = new Connection();
	const sent: ToWorker[] = [];
	const attach = () => link.attach((msg) => sent.push(msg));
	const event = (topic: string, data: unknown) => link.receive({ t: 'ev', topic, data });
	const ready = () => event('session', { status: 'ready', userId: '@me:test' });
	return { link, sent, attach, event, ready };
}

test('a cold start snapshots the intent and drops unopened subscriptions', async () => {
	const { link, sent, attach, ready } = fixture();
	const input = { roomId: '!a:x', body: 'one' };
	const request = link.call('send', input);
	input.body = 'two';
	const cancel = link.watch('timeline:!a:x', () => {});
	attach();
	cancel();
	expect(sent).toEqual([]);
	ready();
	expect(sent).toEqual([{ t: 'req', method: 'send', arg: { roomId: '!a:x', body: 'one' }, id: 1 }]);
	link.receive({ t: 'res', id: 1, ok: true, value: 'accepted' });
	expect(await request).toBe('accepted');
});

test('leader replacement resubscribes once and never redispatches an unconfirmed send', async () => {
	const { link, sent, attach, ready } = fixture();
	const key = 'timeline:!a:x';
	attach();
	ready();
	const a = link.watch(key, () => {});
	const b = link.watch(key, () => {});
	const result = link.call('send', { roomId: '!a:x', body: 'hi' }).catch((e: Error) => e.message);
	attach();
	ready();
	expect(await result).toContain('restarted');
	a(); a(); b();
	expect(sent.map((s) => s.t)).toEqual(['sub', 'req', 'sub', 'unsub']);
});

test('a missing timeline version causes one repair for all observers', async () => {
	const { link, sent, attach, event, ready } = fixture();
	const name = 'timeline:!r:x';
	const received: number[] = [];
	attach();
	ready();
	link.watch(name, (s) => received.push(s.v));
	for (let v = 2; v < 7; v++) event(name, { kind: 'diff', v, base: v - 1, ops: [] });
	expect(sent.filter((s) => s.t === 'req')).toHaveLength(1);
	event(name, { kind: 'snapshot', v: 7, items: [], pagination: 'idle' });
	link.watch(name, (s) => received.push(s.v));
	event(name, { kind: 'diff', v: 8, base: 7, ops: [] });
	await Promise.resolve();
	expect(received).toEqual([7, 8, 8]);
});

test('logout discards held account work before another account can run it', async () => {
	const { link, sent, attach, ready, event } = fixture();
	attach();
	const done = link.call('markRead', { roomId: '!private:x' }).catch((e: Error) => e.message);
	event('session', { status: 'signedOut' });
	ready();
	expect(await done).toContain('Sign in');
	expect(sent).toEqual([]);
});
