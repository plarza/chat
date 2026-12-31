// What a call needs of the account: who is in it, which its room says, and a sealed line to each of their devices. The call itself is the page's
// (web/call.ts): sound and pictures go straight from one to the other.

import { call, requireClient, whenHappens, whenStarted } from './session';
import { callTopic, forgetCall, handle } from './topics';

const MEMBER = 'org.matrix.msc3401.call.member', SIGNAL = 'network.aza.call';
/** How long the room goes on saying that somebody is in a call whose browser was ended. Said again in half of that. */
const LASTS = 1 << 21;

interface Joined { room: string; session: string; again: ReturnType<typeof setInterval> }
let joined: Joined | undefined;
const key = () => `_${requireClient().userId()}_${requireClient().deviceId()}_m.call`;
const say = (room: string, content: object) => call('sendRaw', { roomId: room, type: MEMBER, stateKey: key(), content });
const member = (session: string) => ({
	application: 'm.call', call_id: '', scope: 'm.room', device_id: requireClient().deviceId(), membershipID: session, created_ts: Date.now(), expires: LASTS,
	focus_active: { type: 'network.aza.direct', focus_selection: 'oldest_membership' }, foci_preferred: [{ type: 'network.aza.direct' }], 'm.call.intent': 'video'
});

export interface Member { user: string; device: string; session: string }
const read = (e: { sender?: string; content?: any; origin_server_ts?: number }): Member | undefined => {
	const c = e.content;
	return c?.device_id && c.membershipID && c.focus_active?.type === 'network.aza.direct' && (c.created_ts ?? e.origin_server_ts ?? 0) + (c.expires ?? 0) > Date.now() ? { user: e.sender!, device: c.device_id, session: c.membershipID } : undefined;
};

handle('joinCall', async ({ roomId, session }: { roomId: string; session: string }) => {
	if (joined) await leave();
	const c = requireClient();
	joined = { room: roomId, session, again: setInterval(() => void say(roomId, member(session)).catch(() => {}), LASTS / 2) };
	await call('watchRoom', roomId);
	const before = await call<object[]>('roomState', { roomId, type: MEMBER });
	await opens(roomId);
	const others = before.map(read).filter((m) => m && !(m.user === c.userId() && m.device === c.deviceId()));
	// A room may keep its state to its admins. Whoever is in the call already hears of this one from itself then; the first can't say it anywhere.
	await say(roomId, member(session)).catch((e) => {
		if (others.length) return;
		clearInterval(joined?.again), (joined = undefined), void call('unwatchRoom', roomId).catch(() => {});
		throw e;
	});
	// Who comes first tells the others: later ones only see it in the room.
	if (!others.length) void call('sendRaw', { roomId, type: 'org.matrix.msc4075.rtc.notification', content: { sender_ts: Date.now(), lifetime: 30000, notification_type: 'ring', 'm.mentions': { room: true, user_ids: [] }, application: 'm.call', call_id: '' } }).catch(() => {});
	return { user: c.userId(), device: c.deviceId(), others };
});

/** An admin in a call opens the room's calls to everybody who is in it. */
async function opens(room: string) {
	const now = (await call<any[]>('roomState', { roomId: room, type: 'm.room.power_levels', stateKey: '' }).catch(() => []))[0]?.content;
	if (!now || now.events?.[MEMBER] !== undefined || (now.state_default ?? 50) <= (now.users_default ?? 0)) return;
	await call('sendRaw', { roomId: room, type: 'm.room.power_levels', stateKey: '', content: { ...now, events: { ...now.events, [MEMBER]: now.users_default ?? 0 } } }).catch(() => {});
}

async function leave() {
	const was = joined;
	if (!was) return;
	joined = undefined;
	clearInterval(was.again);
	void call('unwatchRoom', was.room).catch(() => {});
	forgetCall(was.session);
	await say(was.room, {}).catch(() => {});
}
handle('leaveCall', leave);
handle('signalCall', ({ to, content }: { to: Member; content: object }) => call('sendToDevice', { type: SIGNAL, encrypted: true, messages: { [to.user]: { [to.device]: { ...content, room: joined?.room, from: { device: requireClient().deviceId(), session: joined?.session }, to: to.session } } } }));

whenHappens((name, e: { type: string; sender: string; state_key?: string; content: any; origin_server_ts?: number }) => {
	if (!joined) return;
	if (name === 'toDevice') {
		if (e.type === SIGNAL && e.content.room === joined.room && e.content.to === joined.session) callTopic(joined.session).say({ signal: e.content, user: e.sender });
	} else if (name === `roomEvent:${joined.room}` && e.type === MEMBER && e.state_key !== key()) {
		const m = read(e), [, user, device] = /^_?(@.+)_([^_]+)(?:_m\.call)?$/.exec(e.state_key ?? '') ?? [];
		if (m || user === e.sender) callTopic(joined.session).say({ member: m ?? { user, device, session: '' } });
	}
});
// One that was cut off, by a crash or a closed laptop: the rooms still say that this device is in a call, and it isn't.
whenStarted(() => setTimeout(async () => {
	const { knownRooms } = await import('./notify');
	for (const r of knownRooms()) if ((r as { call?: { participants?: string[] } }).call?.participants?.includes(requireClient().userId()) && joined?.room !== r.id) {
		const mine = (await call<any[]>('roomState', { roomId: r.id, type: MEMBER, stateKey: key() }).catch(() => []))[0];
		if (mine?.content?.device_id) void say(r.id, {}).catch(() => {});
	}
}, 8192));
