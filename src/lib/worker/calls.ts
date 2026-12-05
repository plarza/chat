// Voice and video calls: Element Call runs in an iframe as a widget, and this answers it over
// the Matrix widget API (the client side of it): call membership, LiveKit tokens, to-device
// keys. The tab relays postMessage traffic between the iframe and here, as JSON text.

import type { CallStart } from '#lib/protocol.ts';
import { emit, handle, hasSubscribers, topicStarter } from './hub';
import { knownRooms } from './rooms';
import { call, ctx, requireClient, route } from './session';
import { cs } from './api';

interface Call {
	id: string;
	roomId: string;
	/** What the widget may do, as it asked and was allowed. */
	capabilities: string[];
	/** Messages for the widget sent before the tab subscribed. */
	outbox: string[];
	/** Requests sent to the widget, waiting for its answer. */
	waiting: Map<string, (response: unknown) => void>;
	next: number;
	started: boolean;
}

const calls = new Map<string, Call>();

function post(c: Call, message: object) {
	const text = JSON.stringify(message);
	const topic = `call:${c.id}`;
	if (!hasSubscribers(topic)) return void c.outbox.push(text);
	emit(topic, { kind: 'toWidget', message: text }, { snapshot: false });
}

/** A request to the widget; resolves with its answer. */
function ask(c: Call, action: string, data: object = {}): Promise<any> {
	const requestId = `chat-${c.next++}`;
	return new Promise((resolve) => {
		c.waiting.set(requestId, resolve);
		post(c, { api: 'toWidget', widgetId: c.id, requestId, action, data });
	});
}

/** Tells the widget something; it answers, and that's all. */
function tell(c: Call, action: string, data: object) {
	const requestId = `chat-${c.next++}`;
	post(c, { api: 'toWidget', widgetId: c.id, requestId, action, data });
}

// The tab subscribes after startCall resolves; hand it what was sent already.
topicStarter('call', (topic, id) => {
	const c = calls.get(id);
	if (!c) return;
	queueMicrotask(() => {
		for (const m of c.outbox.splice(0)) emit(topic, { kind: 'toWidget', message: m }, { snapshot: false });
	});
});

// ---------------------------------------------------------------------------------------------
// What the widget may see and do
// ---------------------------------------------------------------------------------------------

/** Whether `cap` (as `prefix:type[#key]`) allows `type` (with `key`). */
function allows(c: Call, prefix: string, type: string, key?: string) {
	return c.capabilities.some((cap) => {
		if (!cap.startsWith(`${prefix}:`)) return false;
		const rest = cap.slice(prefix.length + 1);
		const [t, k] = rest.split('#');
		if (t !== type && !(t.endsWith('*') && type.startsWith(t.slice(0, -1)))) return false;
		return k === undefined || key === undefined || k === key;
	});
}

const RECV_STATE = 'org.matrix.msc2762.receive.state_event';
const RECV_EVENT = 'org.matrix.msc2762.receive.event';
const RECV_TODEVICE = 'org.matrix.msc3819.receive.to_device';

/** What a call always needs, whatever Element Call asks for. */
function required(userId: string, deviceId: string) {
	return [
		`${RECV_STATE}:m.room.member`,
		`${RECV_STATE}:m.room.encryption`,
		`${RECV_STATE}:m.room.create`,
		`${RECV_STATE}:org.matrix.msc3401.call.member`,
		`org.matrix.msc2762.send.state_event:org.matrix.msc3401.call.member#_${userId}_${deviceId}`,
		`org.matrix.msc2762.send.state_event:org.matrix.msc3401.call.member#_${userId}_${deviceId}_m.call`,
		`org.matrix.msc2762.send.state_event:org.matrix.msc3401.call.member#${userId}_${deviceId}`,
		`${RECV_EVENT}:io.element.call.encryption_keys`,
		`org.matrix.msc2762.send.event:io.element.call.encryption_keys`,
		`${RECV_EVENT}:m.rtc.notification`,
		`org.matrix.msc2762.send.event:m.rtc.notification`,
		`${RECV_TODEVICE}:io.element.call.encryption_keys`,
		`org.matrix.msc3819.send.to_device:io.element.call.encryption_keys`,
		'org.matrix.msc4157.send.delayed_event',
		'org.matrix.msc4157.update_delayed_event'
	];
}

async function start(c: Call) {
	if (c.started) return;
	c.started = true;
	const asked = await ask(c, 'capabilities');
	const requested: string[] = asked?.capabilities ?? [];
	const client = requireClient();
	// Element Call is this app's own call screen: what it asks for, and what calls need.
	c.capabilities = [...new Set([...requested, ...required(client.userId(), client.deviceId())])];
	await ask(c, 'notify_capabilities', { requested, approved: c.capabilities });
	await call('watchRoom', c.roomId);
	// The state it may read, as it is now.
	const types = [...new Set(c.capabilities.filter((x) => x.startsWith(`${RECV_STATE}:`)).map((x) => x.slice(RECV_STATE.length + 1).split('#')[0]))];
	const state: object[] = [];
	for (const type of types) state.push(...(await call<object[]>('roomState', { roomId: c.roomId, type })));
	if (state.length) tell(c, 'update_state', { state });
}

// What arrives while a call is on: events in its room, and to-device messages.
route('roomEvent', (topic, _kind, ev: { type: string; state_key?: string }) => {
	const roomId = topic.slice('roomEvent:'.length);
	for (const c of calls.values()) {
		if (c.roomId !== roomId || !c.started) continue;
		if (ev.state_key !== undefined) {
			if (allows(c, RECV_STATE, ev.type, ev.state_key)) tell(c, 'update_state', { state: [ev] });
		} else if (allows(c, RECV_EVENT, ev.type)) tell(c, 'send_event', ev);
	}
});

route('toDevice', (_topic, _kind, ev: { type: string }) => {
	for (const c of calls.values()) if (c.started && allows(c, RECV_TODEVICE, ev.type)) tell(c, 'send_to_device', ev);
});

// ---------------------------------------------------------------------------------------------
// What the widget asks
// ---------------------------------------------------------------------------------------------

const SUPPORTED = ['0.0.1', '0.0.2', 'org.matrix.msc2762', 'org.matrix.msc2762_update_state', 'org.matrix.msc2871', 'org.matrix.msc3819', 'org.matrix.msc4039', 'org.matrix.msc4515', 'org.matrix.msc4533'];

let wellKnown: Promise<any> | undefined;
async function rtcTransports(): Promise<unknown[]> {
	try {
		const r = await cs<{ rtc_transports?: unknown[] }>('GET', '/_matrix/client/unstable/org.matrix.msc4143/rtc/transports');
		if (r.rtc_transports?.length) return r.rtc_transports;
	} catch {}
	// The homeserver doesn't say: its well-known might.
	const server = ctx.userId?.split(':').slice(1).join(':');
	wellKnown ??= fetch(`https://${server}/.well-known/matrix/client`).then((r) => r.json()).catch(() => ({}));
	const wk = await wellKnown;
	return wk['org.matrix.msc4143.rtc_foci'] ?? wk['m.rtc_foci'] ?? [];
}

async function answer(c: Call, action: string, data: any): Promise<object> {
	const me = requireClient().userId();
	switch (action) {
		case 'supported_api_versions':
			return { supported_versions: SUPPORTED };
		case 'content_loaded':
			void start(c);
			return {};
		case 'get_openid': {
			const t = await cs<object>('POST', `/_matrix/client/v3/user/${encodeURIComponent(me)}/openid/request_token`, {});
			return { state: 'allowed', ...t };
		}
		case 'org.matrix.msc2876.read_events': {
			const limit = data.limit ?? 50;
			if (data.state_key !== undefined) {
				if (!allows(c, RECV_STATE, data.type)) throw new Error('Not allowed to read that state');
				const key = typeof data.state_key === 'string' ? data.state_key : undefined;
				return { events: await call('roomState', { roomId: c.roomId, type: data.type, stateKey: key }) };
			}
			if (!allows(c, RECV_EVENT, data.type)) throw new Error('Not allowed to read those events');
			return { events: await call('roomEvents', { roomId: c.roomId, type: data.type, limit }) };
		}
		case 'send_event': {
			const state = data.state_key !== undefined;
			const cap = state ? 'org.matrix.msc2762.send.state_event' : 'org.matrix.msc2762.send.event';
			if (!allows(c, cap, data.type, state ? data.state_key : undefined)) throw new Error('Not allowed to send that');
			const r = await call<{ event_id?: string; delay_id?: string }>('sendRaw', {
				roomId: c.roomId,
				type: data.type,
				stateKey: data.state_key,
				content: data.content,
				delayMs: data.delay,
				stickyMs: data.sticky_duration_ms
			});
			return r.delay_id ? { delay_id: r.delay_id } : { room_id: c.roomId, event_id: r.event_id };
		}
		case 'send_to_device':
			if (!c.capabilities.includes(`org.matrix.msc3819.send.to_device:${data.type}`)) throw new Error('Not allowed to send that');
			await call('sendToDevice', { type: data.type, encrypted: !!data.encrypted, messages: data.messages });
			return {};
		case 'org.matrix.msc4157.update_delayed_event':
			await cs('POST', `/_matrix/client/unstable/org.matrix.msc4140/delayed_events/${encodeURIComponent(data.delay_id)}/${encodeURIComponent(data.action)}`, {});
			return {};
		case 'org.matrix.msc4515.get_rtc_transports':
			return { rtc_transports: await rtcTransports() };
		case 'org.matrix.msc4533.rtc_livekit_get_token': {
			const r = await cs<{ jwt: string }>('POST', '/_matrix/client/unstable/io.element.msc4195/rtc/livekit/get_token', data);
			return { jwt: r.jwt };
		}
		case 'org.matrix.msc4533.rtc_livekit_delegate_delayed_leave':
			await cs('POST', '/_matrix/client/unstable/io.element.msc4195/rtc/livekit/delegate_delayed_leave', data);
			return {};
		case 'org.matrix.msc4039.download_file': {
			const [bytes] = await requireClient().media(JSON.stringify({ url: data.content_uri }), undefined, undefined, undefined);
			let s = '';
			for (const b of bytes as Uint8Array) s += String.fromCharCode(b);
			return { file: btoa(s) };
		}
		case 'im.vector.hangup':
		case 'io.element.close':
			queueMicrotask(() => end(c.id));
			return {};
		default:
			// set_always_on_screen, io.element.join, device mute and the like: noted.
			return {};
	}
}

handle('startCall', async (a: CallStart) => {
	const client = requireClient();
	const room = knownRooms().find((r) => r.id === a.roomId);
	const callId = crypto.randomUUID();
	const dm = !!room?.isDm;
	const intent =
		a.intent === 'join' ? (dm ? (a.voiceOnly ? 'join_existing_dm_voice' : 'join_existing_dm') : 'join_existing') : dm ? (a.voiceOnly ? 'start_call_dm_voice' : 'start_call_dm') : 'start_call';
	const params = new URLSearchParams({
		userId: client.userId(),
		roomId: a.roomId,
		widgetId: callId,
		displayName: (await call<string | undefined>('profile', client.userId()).then((p: any) => p?.displayName).catch(() => undefined)) ?? client.userId(),
		lang: a.language,
		theme: a.theme,
		clientId: 'network.aza.chat',
		deviceId: client.deviceId(),
		baseUrl: client.homeserver(),
		parentUrl: a.parentUrl,
		confineToRoom: 'true',
		appPrompt: 'false',
		preload: 'false',
		hideScreensharing: 'false',
		controlledAudioDevices: 'false',
		perParticipantE2EE: String(!!room?.isEncrypted),
		intent
	});
	const url = `${a.elementCallUrl}#?${params.toString()}`;
	calls.set(callId, { id: callId, roomId: a.roomId, capabilities: [], outbox: [], waiting: new Map(), next: 0, started: false });
	return { callId, url };
});

handle('callMessage', async (a: { callId: string; message: string }) => {
	const c = calls.get(a.callId);
	if (!c) return;
	const m = JSON.parse(a.message);
	if (m.api === 'toWidget') {
		// The widget's answer to something asked of it.
		c.waiting.get(m.requestId)?.(m.response);
		c.waiting.delete(m.requestId);
		return;
	}
	if (m.api !== 'fromWidget') return;
	let response: object;
	try {
		response = await answer(c, m.action, m.data ?? {});
	} catch (e) {
		response = { error: { message: (e as Error).message ?? String(e) } };
	}
	post(c, { ...m, response });
});

function end(callId: string) {
	const c = calls.get(callId);
	if (!c) return;
	calls.delete(callId);
	if (![...calls.values()].some((o) => o.roomId === c.roomId)) void call('unwatchRoom', c.roomId).catch(() => {});
	emit(`call:${callId}`, { kind: 'ended' }, { snapshot: false });
}

handle('endCall', (callId: string) => end(callId));
