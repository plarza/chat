// Voice and video calls: Element Call runs in an iframe as a widget, and the SDK's widget
// driver answers it (sending and reading call membership, LiveKit tokens, to-device keys).
// The tab relays postMessage traffic between the iframe and this driver.

import type { CallStart } from '#lib/protocol.ts';
import { emit, handle, hasSubscribers, topicStarter } from './hub';
import { getRoom } from './rooms';
import { ctx, requireClient } from './session';
import {
	EncryptionState,
	EncryptionSystem,
	generateWebviewUrl,
	getElementCallRequiredPermissions,
	Intent,
	makeWidgetDriver,
	newVirtualElementCallWidget,
	type WidgetCapabilities,
	type WidgetDriverHandleInterface
} from './sdk';

interface Call {
	id: string;
	handle: WidgetDriverHandleInterface;
	stopped: boolean;
	/** Messages for the widget sent before the tab subscribed. */
	outbox: string[];
}

const calls = new Map<string, Call>();

function toWidget(call: Call, message: string) {
	const topic = `call:${call.id}`;
	if (!hasSubscribers(topic)) return void call.outbox.push(message);
	emit(topic, { kind: 'toWidget', message }, { snapshot: false });
}

// The tab subscribes after startCall resolves; hand it what the driver already sent.
topicStarter('call', (topic, id) => {
	const call = calls.get(id);
	if (!call) return;
	queueMicrotask(() => {
		for (const m of call.outbox.splice(0)) emit(topic, { kind: 'toWidget', message: m }, { snapshot: false });
	});
});

handle('startCall', async (a: CallStart) => {
	const client = requireClient();
	const room = getRoom(a.roomId);
	const callId = crypto.randomUUID();
	const isDm = await room.isDirect();
	const encrypted = (await room.latestEncryptionState()) === EncryptionState.Encrypted;

	const intent = a.intent === 'join'
		? isDm ? (a.voiceOnly ? Intent.JoinExistingDmVoice : Intent.JoinExistingDm) : Intent.JoinExisting
		: isDm ? (a.voiceOnly ? Intent.StartCallDmVoice : Intent.StartCallDm) : Intent.StartCall;

	const settings = newVirtualElementCallWidget(
		{
			elementCallUrl: a.elementCallUrl,
			widgetId: callId,
			parentUrl: a.parentUrl,
			fontScale: undefined,
			font: undefined,
			encryption: encrypted ? new EncryptionSystem.PerParticipantKeys() : new EncryptionSystem.Unencrypted(),
			posthogUserId: undefined,
			posthogApiHost: undefined,
			posthogApiKey: undefined,
			rageshakeSubmitUrl: undefined,
			sentryDsn: undefined,
			sentryEnvironment: undefined
		} as never,
		{
			intent,
			skipLobby: undefined,
			header: undefined,
			hideHeader: undefined,
			preload: false,
			appPrompt: false,
			confineToRoom: true,
			hideScreensharing: false,
			controlledAudioDevices: false,
			sendNotificationType: undefined
		} as never
	);

	const url = await generateWebviewUrl(settings, room, {
		clientId: 'network.aza.chat',
		languageTag: a.language,
		theme: a.theme
	});

	const { driver, handle } = makeWidgetDriver(settings);
	const call: Call = { id: callId, handle, stopped: false, outbox: [] };
	calls.set(callId, call);

	const required = getElementCallRequiredPermissions(client.userId(), client.deviceId());
	// Element Call asks for what it needs; grant it plus the base set the SDK says calls require.
	void driver
		.run(room, {
			async acquireCapabilities(requested: WidgetCapabilities): Promise<WidgetCapabilities> {
				return {
					...requested,
					read: dedupe([...requested.read, ...required.read]),
					send: dedupe([...requested.send, ...required.send]),
					requiresClient: requested.requiresClient || required.requiresClient,
					updateDelayedEvent: true,
					sendDelayedEvent: true,
					rtcTransports: true,
					rtcLivekitGetToken: true,
					rtcLivekitDelegateDelayedLeave: true
				};
			}
		})
		.finally(() => {
			call.stopped = true;
			calls.delete(callId);
			emit(`call:${callId}`, { kind: 'ended' }, { snapshot: false });
		});

	// Pump messages from the driver to the widget.
	void (async () => {
		while (!call.stopped) {
			const message = await handle.recv();
			if (message === undefined) break;
			toWidget(call, message);
		}
	})();

	void ctx;
	return { callId, url };
});

function dedupe<T>(list: T[]): T[] {
	const seen = new Set<string>();
	return list.filter((x) => {
		const k = JSON.stringify(x, (_, v) => (typeof v === 'bigint' ? String(v) : v));
		if (seen.has(k)) return false;
		seen.add(k);
		return true;
	});
}

handle('callMessage', (a: { callId: string; message: string }) => {
	calls.get(a.callId)?.handle.send(a.message);
});

handle('endCall', (callId: string) => {
	const call = calls.get(callId);
	if (!call) return;
	call.stopped = true;
	calls.delete(callId);
});
