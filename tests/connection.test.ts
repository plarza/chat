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

test('a text send keeps its transaction across a handoff to the same Matrix device', async () => {
	const { link, sent, attach, event } = fixture();
	const device = { status: 'ready', userId: '@me:test', deviceId: 'one', homeserver: 'https://test' };
	attach();
	event('session', device);
	const original = { roomId: '!a:x', body: 'once', transactionId: crypto.randomUUID() };
	const result = link.call('send', original).catch((e: Error) => e.message);
	original.body = 'changed';
	attach();
	event('session', { status: 'restoring' });
	expect(sent).toHaveLength(1);
	event('session', device);
	event('session', device);
	expect(sent).toHaveLength(2);
	expect(sent[1]).toEqual(sent[0]);
	expect(sent[1]).toMatchObject({ arg: { transactionId: original.transactionId, body: 'once' } });
	link.receive({ t: 'res', id: 1, ok: true, value: original.transactionId });
	expect(await result).toBe(original.transactionId);
});

test('a replacement login cannot inherit an in-flight text send', async () => {
	for (const change of [{ deviceId: 'two' }, { userId: '@other:test' }, { homeserver: 'https://other' }, { deviceId: undefined }]) {
		const { link, sent, attach, event } = fixture();
		const device = { status: 'ready', userId: '@me:test', deviceId: 'one', homeserver: 'https://test' };
		attach();
		event('session', device);
		const result = link.call('send', { transactionId: crypto.randomUUID(), roomId: '!private:x', body: 'mine' });
		const rejected = expect(result).rejects.toThrow('Sign in');
		attach();
		const held = expect(link.call('markRead', { roomId: '!private:x' })).rejects.toThrow('Sign in');
		event('session', { ...device, ...change });
		expect(sent).toHaveLength(1);
		await Promise.all([held, rejected]);
	}
});
