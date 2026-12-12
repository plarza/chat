// Isolated native SDK test. The tiny sync fixture lets an edit or a redaction arrive
// independently of its target, even after the room's loaded tail stopped including it.
import { beforeAll, expect, test } from 'bun:test';
import { buildDriver, Engine, removeStores } from './engine-driver';
import type { MessageHit, TimelineState } from '../src/lib/protocol.ts';

// Cold Rust builds have their own setup budget, separate from the sync assertions.
beforeAll(buildDriver, 600_000);

test('search agrees with history about who can edit, deleting an edit and deleting an unloaded message', async () => {
	const room = '!room:example.org';
	const topic = 'timeline:' + room;
	let ts = 0;
	const message = (body: string) => ({
		type: 'm.room.message', event_id: '$' + body, sender: '@ana:example.org',
		origin_server_ts: ++ts, content: { msgtype: 'm.text', body }
	});
	const edit = (target: string, body: string) => ({
		...message(body),
		content: { 'm.relates_to': { rel_type: 'm.replace', event_id: '$' + target }, 'm.new_content': { msgtype: 'm.text', body } }
	});
	const redact = (id: string) => ({
		...message('remove-' + id), type: 'm.room.redaction', content: { redacts: '$' + id }
	});
	const initial = [
		message('unloaded'), ...Array.from({ length: 210 }, (_, i) => message('filler' + i)),
		message('authentic'), { ...edit('authentic', 'impostor'), sender: '@other:example.org' },
		message('original'), edit('original', 'previous'), edit('original', 'withdrawn'),
		message('restored'), edit('restored', 'retracted'),
		message('tied'), { ...edit('tied', 'winner'), origin_server_ts: 500 }, { ...edit('tied', 'loser'), origin_server_ts: 500 }
	];
	const next = [redact('unloaded'), redact('withdrawn'), redact('retracted'), message('synced')];
	const release = Promise.withResolvers<void>();
	const server = Bun.serve({
		port: 0, hostname: '127.0.0.1',
		async fetch(req) {
			const url = new URL(req.url);
			const path = url.pathname;
			// The winning edit lies outside the window returned around the search hit.
			if (path.includes('/context/')) return Response.json({ event: initial.find(e => e.event_id === '$original') });
			if (path.endsWith('/versions')) return Response.json({ versions: ['v1.11'], unstable_features: { 'org.matrix.simplified_msc3575': true } });
			if (path.endsWith('/login')) return Response.json(req.method === 'GET' ? { flows: [{ type: 'm.login.password' }] } : { user_id: '@tester:example.org', access_token: 'test', device_id: 'TEST' });
			if (path.endsWith('/sync')) {
				const pos = url.searchParams.get('pos');
				if (pos === '1') await release.promise;
				if (pos === '2') { await Bun.sleep(500); return Response.json({ pos }); }
				return Response.json({ pos: pos ? '2' : '1', lists: { all: { count: pos ? 1 : 2 } }, rooms: {
					'!former:example.org': pos ? { membership: 'leave' } : { name: 'Former', membership: 'join', timeline: [message('previously')] },
					[room]: { name: 'Fixture', membership: 'join', timeline: pos ? next : initial }
				} });
			}
			if (path.includes('/keys/')) return Response.json({ one_time_key_counts: { signed_curve25519: 50 }, device_keys: {}, failures: {} });
			return Response.json({ errcode: 'M_NOT_FOUND', error: 'test' }, { status: 404 });
		}
	});
	const e = new Engine();
	const search = async (term: string) => (await e.call('searchMessages', { term, roomIds: [room] }) as MessageHit[]).map(h => h.text);
	try {
		await e.signIn('http://127.0.0.1:' + server.port, 'tester', 'test');
		await e.until('rooms', 'Fixture');
		expect(await search('withdrawn')).toEqual(['withdrawn']);
		const first = () => e.call('searchMessages', { term: 'previous', limit: 1 });
		expect(await first()).toMatchObject([{ text: 'previously' }]);
		release.resolve();
		await e.until('rooms', 'synced');
		// A match from a chat we left must not hide the only result we can still open.
		expect(await first()).toMatchObject([{ text: 'previous' }]);
		await e.run('subscribe', topic);
		for (let i = 0; i < 6; i++) {
			if (await e.call('paginate', { roomId: room, count: 100 })) break;
		}
		await e.call('timelineSnapshot', { topic });
		const state = e.events.findLast(ev => ev.ev === topic && ev.kind === 'snapshot')!.data as TimelineState;
		const item = (id: string) => state.items.find(i => i.kind === 'event' && i.eventId === '$' + id);
		const result = {
			authentic: await search('authentic'), impostor: await search('impostor'),
			previous: await search('previous'), withdrawn: await search('withdrawn'),
			restored: await search('restored'), retracted: await search('retracted'),
			winner: await search('winner'), loser: await search('loser'),
			unloaded: await search('unloaded'), deleted: item('unloaded')
		};
		expect(item('authentic')).toMatchObject({ content: { body: 'authentic' } });
		expect(item('original')).toMatchObject({ content: { body: 'previous' } });
		expect(item('restored')).toMatchObject({ content: { body: 'restored' } });
		expect(result).toMatchObject({
			authentic: ['authentic'], impostor: [], previous: ['previous'], withdrawn: [], unloaded: [],
			restored: ['restored'], retracted: [], winner: ['winner'], loser: [],
			deleted: { content: { type: 'redacted' } }
		});
		expect(item('tied')).toMatchObject({ content: { body: 'winner' } });
		const jump = topic + '|at:$original';
		await e.run('subscribe', jump);
		const context = e.events.findLast(ev => ev.ev === jump && ev.kind === 'snapshot')!.data as TimelineState;
		expect(context.items.find(i => i.kind === 'event')).toMatchObject({ eventId: '$original', content: { body: 'previous' } });
	} finally {
		release.resolve();
		e.stop();
		server.stop(true);
		removeStores();
	}
}, 30_000);
