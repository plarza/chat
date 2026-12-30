// A call: Element Call in a frame over the canvas, on our own origin, where C says it stands. The worker answers what it asks (src/lib/worker/calls.ts).
import { call, callTopic } from './engine.ts';

export function calling(says: (room: string | null) => void) {
	let frame: HTMLIFrameElement | undefined, room = '', id = '', topic: { stop(): void } | undefined;
	const ends = () => {
		if (id) void call('endCall', id).catch(() => {});
		topic?.stop(), frame?.remove();
		frame = topic = undefined, id = '';
		says(null);
	};
	addEventListener('message', (e) => {
		if (!frame || e.source !== frame.contentWindow || e.origin !== location.origin || !id) return;
		const data = e.data as { api?: string; action?: string };
		if (data?.api !== 'fromWidget' && data?.api !== 'toWidget') return;
		void call('callMessage', { callId: id, message: JSON.stringify(data) });
		if (data.api === 'fromWidget' && (data.action === 'im.vector.hangup' || data.action === 'io.element.close')) ends();
	});
	return {
		async begins(roomId: string, joins: boolean) {
			if (frame) { ends(); if (room === roomId) return; }          // the same button leaves it
			room = roomId;
			const f = (frame = Object.assign(document.createElement('iframe'), { title: 'Call', allow: 'camera; microphone; display-capture; autoplay; clipboard-write; screen-wake-lock' }));
			f.style.cssText = 'position:fixed;border:0;display:none;box-shadow:0 8px 40px #0004';
			document.body.append(f);
			says(roomId);
			try {
				const r = await call('startCall', { roomId, elementCallUrl: new URL('/element-call/index.html', location.origin).href, parentUrl: location.href, intent: joins ? 'join' : 'start', theme: document.documentElement.style.colorScheme === 'light' || (document.documentElement.style.colorScheme !== 'dark' && matchMedia('(prefers-color-scheme: light)').matches) ? 'light' : 'dark', language: navigator.language });
				if (frame !== f) return void call('endCall', r.callId);
				id = r.callId;
				topic = callTopic(id, (all) => { for (const e of all) e.kind === 'ended' ? ends() : f.contentWindow?.postMessage(JSON.parse(e.message), location.origin); });
				f.src = r.url;
			} catch (e) { console.warn('[call]', e); if (frame === f) ends(); }
		},
		at(x: number, y: number, w: number, h: number, round: number) {
			if (frame) Object.assign(frame.style, { display: w > 0 ? 'block' : 'none', left: `${x}px`, top: `${y}px`, width: `${w}px`, height: `${h}px`, borderRadius: `${round}px` });
		},
	};
}
