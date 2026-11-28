// Shows the worker's notifications in this tab, and tells it where this tab's attention is.

import type { Notice } from '#lib/protocol.ts';
import { sdk, subscribe, tabId } from './bridge.ts';
import { avatarUrl } from './media.ts';
import { prefs, type Sound } from './prefs.svelte.ts';
import { ui } from './state.svelte.ts';
import { native } from './native.ts';

// In the iOS app notifications are the system's, shown while the app is in the background.
export function nativePermission(): 'default' | 'granted' | 'denied' {
	try {
		return (localStorage.getItem('native.notifications') as 'granted' | 'denied' | null) ?? 'default';
	} catch {
		return 'default';
	}
}
export async function requestNativeNotifications(): Promise<'granted' | 'denied'> {
	const granted = !!(await native?.post({ kind: 'notifications' }).catch(() => false));
	const p = granted ? 'granted' : 'denied';
	try {
		localStorage.setItem('native.notifications', p);
	} catch {}
	return p;
}

export function reportFocus() {
	sdk.tabFocus({ focused: document.visibilityState === 'visible' && document.hasFocus(), roomId: ui.roomId }).catch(() => {});
}

let audio: AudioContext | undefined;
/** A soft two-note chime, made on the spot rather than shipped as a file. */
function chime() {
	try {
		audio ??= new AudioContext();
		const t = audio.currentTime;
		for (const [i, freq] of [880, 1320].entries()) {
			const osc = audio.createOscillator();
			const gain = audio.createGain();
			osc.type = 'sine';
			osc.frequency.value = freq;
			gain.gain.setValueAtTime(0, t + i * 0.09);
			gain.gain.linearRampToValueAtTime(0.12, t + i * 0.09 + 0.01);
			gain.gain.exponentialRampToValueAtTime(0.0001, t + i * 0.09 + 0.35);
			osc.connect(gain).connect(audio.destination);
			osc.start(t + i * 0.09);
			osc.stop(t + i * 0.09 + 0.4);
		}
	} catch {}
}

let ping: HTMLAudioElement | undefined;
/** Play a notification sound (also used to preview one in settings). */
export function playSound(sound: Sound) {
	if (sound === 'chime') chime();
	else if (sound === 'ping') {
		ping ??= new Audio('/sounds/ping.mp3');
		ping.currentTime = 0;
		void ping.play().catch(() => {});
	}
}

async function show(n: Notice) {
	if (n.tab && n.tab !== tabId) return;
	if (native) {
		if (document.visibilityState === 'visible') playSound(prefs.sound);
		else if (prefs.notifications) void native.post({ kind: 'notify', title: n.title, body: n.body, roomId: n.roomId }).catch(() => {});
		return;
	}
	playSound(prefs.sound);
	if (!prefs.notifications || typeof Notification === 'undefined' || Notification.permission !== 'granted') return;
	const icon = n.icon ? await avatarUrl(n.icon, 96).catch(() => undefined) : undefined;
	const note = new Notification(n.title, { body: n.body, icon, tag: n.roomId });
	note.onclick = () => {
		window.focus();
		ui.reveal(n.roomId);
		note.close();
	};
}

export function startNotifications() {
	// The app asks once, the first time it's signed in.
	if (native && prefs.notifications && nativePermission() === 'default') {
		const stop = subscribe('session', (s) => {
			if (s.status !== 'ready') return;
			queueMicrotask(() => stop());
			void requestNativeNotifications();
		});
	}
	subscribe('notify', (n) => void show(n));
	for (const ev of ['focus', 'blur', 'visibilitychange']) window.addEventListener(ev, reportFocus);
	reportFocus();
}
