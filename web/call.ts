// A call, over the conversation it is in: each hears and sees each straight from the other, sealed between the two (DTLS), and what they have to tell
// each other first goes through their encrypted line (lib/worker/calls.ts). So nobody on the way can listen, and there is no server in it, but for two
// whose networks don't let them meet: they do in ours (../relay), which can't open what it carries.
import { call, callTopic } from './engine.ts';

interface Member { user: string; device: string; session: string }
type Track = 'voice' | 'camera' | 'screen';
interface Peer {
	who: Member;
	pc: RTCPeerConnection;
	says: RTCDataChannel;
	sends: Partial<Record<Track, RTCRtpSender>>;
	tiles: Map<string, Tile>;
	/** What it says it shows. */
	shows: Partial<Record<Track, boolean>>;
	/** One of the two offers, the other answers: which is clear from their names, so they never both do. */
	offers: boolean;
	ice: RTCIceCandidate[];
	turn: Promise<unknown>;
	timer?: ReturnType<typeof setTimeout>;
	lost?: ReturnType<typeof setTimeout>;
}
interface Tile { at: HTMLElement; film: HTMLVideoElement }

const RELAY = ((globalThis as any).chatRelay as string | undefined) ?? 'chat.aza.network:443';
const ICE: RTCConfiguration = {
	iceServers: [{ urls: `stun:${RELAY}` }, { urls: `turn:${RELAY}?transport=udp`, username: 'chat', credential: 'chat' }],
	iceTransportPolicy: (globalThis as any).chatRelayOnly ? 'relay' : 'all', bundlePolicy: 'max-bundle'
};
const ICONS = {
	voice: 'M12 3a3 3 0 0 0-3 3v5a3 3 0 0 0 6 0V6a3 3 0 0 0-3-3ZM6 11a6 6 0 0 0 12 0M12 17v4',
	camera: 'M4 7.5h9.5a1.5 1.5 0 0 1 1.5 1.5v6a1.5 1.5 0 0 1-1.5 1.5H4A1.5 1.5 0 0 1 2.500 15V9A1.5 1.5 0 0 1 4 7.500ZM15 11l5.500-3v8L15 13',
	screen: 'M3.500 5h17a1 1 0 0 1 1 1v10a1 1 0 0 1-1 1h-17a1 1 0 0 1-1-1V6a1 1 0 0 1 1-1ZM8.500 20h7M12 14V8.500M9.500 10.500 12 8l2.500 2.500',
	leave: 'M2 14c5.500-5.300 14.500-5.300 20 0l-2.300 3-4.400-1.700v-2.500c-2.200-.6-4.400-.6-6.600 0v2.500L4.300 17 2 14Z'
};
const STYLE = `.call{position:fixed;display:none;flex-direction:column;background:#111;color:#fff;overflow:hidden;box-shadow:0 8px 40px #0004;font:600 13px -apple-system,system-ui,sans-serif;container-type:size;user-select:none}
.call .all{flex:1;display:grid;gap:6px;padding:6px;min-height:0;grid-auto-rows:minmax(0,1fr)}
.call .one{position:relative;background:#222;border-radius:14px;overflow:hidden;display:grid;place-items:center;transition:box-shadow .16s}
.call .one.talks{box-shadow:inset 0 0 0 2.5px #34c759}
.call video{position:absolute;inset:0;width:100%;height:100%;object-fit:cover;opacity:0;transition:opacity .16s}
.call .seen video{opacity:1}.call .whole video{object-fit:contain}.call .me video{transform:scaleX(-1)}
.call .face{width:min(30cqmin,96px);aspect-ratio:1;border-radius:50%;background:#3a3a3c center/cover;display:grid;place-items:center;font-size:min(12cqmin,38px)}
.call .name{position:absolute;left:10px;bottom:8px;padding:3px 9px;border-radius:10px;background:#0008;backdrop-filter:blur(12px);max-width:calc(100% - 20px);overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.call .name.off::after{content:' · muted';opacity:.7}
.call .bar{display:flex;justify-content:center;gap:14px;padding:6px 0 14px}
.call button{all:unset;width:46px;height:46px;border-radius:50%;background:#3a3a3c;display:grid;place-items:center;cursor:default;transition:background .16s,transform .16s}
.call button:active{transform:scale(.92)}.call button:focus-visible{box-shadow:0 0 0 3px #0a84ff}
.call button[aria-pressed=false]{background:#fff;color:#111}.call button.leave{background:#ff3b30}.call button[data-what=screen][aria-pressed=false]{background:#3a3a3c;color:#fff}.call button[data-what=screen][aria-pressed=true]{background:#34c759}
.call svg{width:23px;height:23px;fill:none;stroke:currentColor;stroke-width:1.700;stroke-linecap:round;stroke-linejoin:round}
.call .says{position:absolute;inset:auto 0 76px;text-align:center;font-weight:500;opacity:.8}
@container (max-height:240px){.call .bar{position:absolute;inset:auto 0 0;padding-bottom:8px;gap:8px;opacity:0;transition:opacity .16s}.call button{width:34px;height:34px}.call svg{width:18px;height:18px}.call .says{display:none}}
@container (max-height:240px){.call:hover .bar{opacity:1}}`;

/** Each of them gets a picture of its own: what one is worth goes down with how many there are. */
const worth = (others: number) => (others < 2 ? { maxBitrate: 1 << 22, scaleResolutionDownBy: 1 } : others < 4 ? { maxBitrate: 1 << 20, scaleResolutionDownBy: 1.5 } : { maxBitrate: 1 << 19, scaleResolutionDownBy: 3 });
const TRACKS = ['voice', 'camera', 'screen'] as const;
/** The chip makes HEVC itself, at next to no cost; AV1 is best at what stands still with sharp edges. */
const FIRST = { camera: ['H265', 'AV1', 'VP9', 'H264', 'VP8'], screen: ['AV1', 'H265', 'VP9', 'H264', 'VP8'] };
const codecs = (what: 'camera' | 'screen') => {
	const at = (c: RTCRtpCodec) => FIRST[what].indexOf(c.mimeType.slice(6)), makes = new Set(RTCRtpSender.getCapabilities('video')?.codecs.map((c) => c.mimeType));
	const all = RTCRtpReceiver.getCapabilities('video')?.codecs ?? [], known = all.filter((c) => at(c) >= 0 && makes.has(c.mimeType));
	return [...known.sort((a, b) => at(a) - at(b)), ...all.filter((c) => at(c) < 0)];
};
const name = (m: Member) => `${m.user} ${m.device}`;

class Call {
	readonly session = crypto.randomUUID();
	readonly at = document.createElement('div');
	readonly #all: HTMLElement;
	readonly #says: HTMLElement;
	readonly #peers = new Map<string, Peer>();
	readonly #mine: Partial<Record<Track, MediaStreamTrack>> = {};
	readonly #on: Record<Track, boolean> = { voice: true, camera: true, screen: false };
	readonly #buttons = {} as Record<Track, HTMLButtonElement>;
	readonly #faces = new Map<string, Promise<{ name: string; face?: string }>>();
	#me!: Tile;
	#own?: { user: string; device: string };
	#topic?: { stop(): void };
	#hears?: ReturnType<typeof setInterval>;
	over = false;

	constructor(readonly room: string, private readonly ended: () => void) {
		this.at.className = 'call', this.at.setAttribute('role', 'region'), this.at.setAttribute('aria-label', 'Call');
		this.at.innerHTML = `<style>${STYLE}</style><div class=all></div><div class=says role=status></div><div class=bar></div>`;
		this.#all = this.at.querySelector('.all')!, this.#says = this.at.querySelector('.says')!;
		for (const [what, says] of [['voice', 'Microphone'], ['camera', 'Camera'], ['screen', 'Share the screen']] as const) this.#buttons[what] = this.#button(what, says, () => void this.#turn(what, !this.#on[what]));
		this.#button('leave', 'Leave', () => this.leave());
		this.#shown();
	}
	#button(what: Track | 'leave', says: string, does: () => void) {
		const b = document.createElement('button');
		b.type = 'button', b.dataset.what = what, b.className = what, b.title = says, b.ariaLabel = says, b.onclick = does;
		b.innerHTML = `<svg viewBox="0 0 24 24"><path d="${ICONS[what]}"/></svg>`;
		return this.at.querySelector('.bar')!.append(b), b;
	}

	async begins() {
		document.body.append(this.at);
		this.#me = this.#tile('', 'me');
		// What there is: a camera that somebody else has, or that isn't there, doesn't keep anybody from talking.
		const sound = { echoCancellation: true, noiseSuppression: true, autoGainControl: true }, picture = { width: { ideal: 1920 }, height: { ideal: 1080 }, frameRate: { ideal: 30 } };
		const media = await navigator.mediaDevices.getUserMedia({ audio: sound, video: picture }).catch(() => navigator.mediaDevices.getUserMedia({ audio: sound })).catch(() => undefined);
		if (this.over) return media?.getTracks().forEach((t) => t.stop());
		[this.#mine.voice] = media?.getAudioTracks() ?? [], [this.#mine.camera] = media?.getVideoTracks() ?? [];
		this.#on.voice = !!this.#mine.voice, this.#on.camera = !!this.#mine.camera;
		if (this.#mine.camera) this.#mine.camera.contentHint = 'motion';
		this.#shown();
		this.#topic = callTopic(this.session, (all) => { for (const e of all) e.signal ? void this.#hear({ user: e.user, ...e.signal.from }, e.signal) : this.#sees(e.member); });
		const joined = (await call('joinCall', { roomId: this.room, session: this.session }).catch((e) => void console.warn('[call]', e))) as { user: string; device: string; others: Member[] } | undefined;
		if (!joined) return this.#shown('Only an admin can start a call here');
		const { user, device, others } = joined;
		if (this.over) return void call('leaveCall').catch(() => {});
		this.#own = { user, device }, void this.#named(this.#me, user, true);
		for (const m of others) this.#peer(m);
		this.#shown();
		this.#hears = setInterval(() => this.#talks(), 128);
	}
	leave() {
		if (this.over) return;
		this.over = true;
		for (const p of [...this.#peers.values()]) { if (p.says.readyState === 'open') p.says.send('{"bye":true}'); setTimeout(() => this.#gone(p), 64); }
		for (const t of Object.values(this.#mine)) t?.stop();
		clearInterval(this.#hears), this.#topic?.stop(), this.at.remove();
		void call('leaveCall').catch(() => {});
		this.ended();
	}

	// ---- the others
	#sees(m: Member) {
		const had = this.#peers.get(name(m));
		if (had && had.who.session !== m.session) this.#gone(had);
		if (m.session && this.#own && !(m.user === this.#own.user && m.device === this.#own.device)) this.#peers.has(name(m)) || this.#peer(m);
		this.#shown();
	}
	#peer(who: Member): Peer {
		const pc = new RTCPeerConnection(ICE), says = pc.createDataChannel('says', { negotiated: true, id: 1 });
		const p: Peer = { who, pc, says, sends: {}, tiles: new Map(), shows: {}, offers: name(this.#own as Member) > name(who), ice: [], turn: Promise.resolve() };
		this.#peers.set(name(who), p);
		// Three places in the same order on both sides: whatever is turned on later has its own already.
		if (p.offers) { for (const what of TRACKS) pc.addTransceiver(what === 'voice' ? 'audio' : 'video', { direction: 'sendrecv' }); this.#gives(p); } else this.#signal(p, { here: true });
		says.onopen = () => this.#tell(p), says.onmessage = (e) => { const said = JSON.parse(e.data); said.bye ? (this.#gone(p), this.#shown()) : (p.shows = said, this.#tiles(p)); };
		pc.ontrack = () => this.#tiles(p);
		pc.onnegotiationneeded = () => { if (p.offers) void this.#offer(p).catch((e) => console.warn('[call]', e)); };
		pc.onicecandidate = ({ candidate }) => { if (candidate) p.ice.push(candidate), (p.timer ??= setTimeout(() => { p.timer = undefined, this.#signal(p, { ice: p.ice.splice(0) }); }, 32)); };
		pc.onconnectionstatechange = () => {
			clearTimeout(p.lost);
			if (pc.connectionState === 'failed' && p.offers) pc.restartIce();
			// Gone without a word: the room says so only later.
			if (pc.connectionState === 'failed' || pc.connectionState === 'disconnected') p.lost = setTimeout(() => { this.#gone(p), this.#shown(); }, 32768);
			this.#shown();
		};
		this.#tiles(p), this.#share();
		return p;
	}
	#gone(p: Peer) {
		clearTimeout(p.timer), clearTimeout(p.lost), p.pc.close();
		for (const t of p.tiles.values()) t.at.remove();
		if (this.#peers.get(name(p.who)) === p) this.#peers.delete(name(p.who));
		this.#share();
	}
	#signal(p: Peer, content: object) { if (!this.over) void call('signalCall', { to: p.who, content: JSON.parse(JSON.stringify(content)) }).catch((e) => console.warn('[call]', e)); }
	async #hear(who: Member, { sdp, ice }: { sdp?: RTCSessionDescriptionInit; ice?: RTCIceCandidateInit[] }) {
		if (this.over || !this.#own) return;
		let p = this.#peers.get(name(who));
		if (p && p.who.session !== who.session) this.#gone(p), (p = undefined);
		p ??= this.#peer(who);
		const { pc } = p;
		// One after the other: a candidate is of use only once what it belongs to has been taken in.
		await (p.turn = p.turn.then(async () => {
			if (sdp) {
				await pc.setRemoteDescription(sdp);
				if (sdp.type === 'offer') this.#gives(p), await this.#offer(p);
			}
			for (const c of ice ?? []) await pc.addIceCandidate(c);
		}).catch((e) => console.warn('[call]', e)));
	}
	async #offer(p: Peer) { await p.pc.setLocalDescription(), this.#signal(p, { sdp: p.pc.localDescription }); }
	/** What I show goes into its three places. */
	#gives(p: Peer) {
		p.pc.getTransceivers().forEach((t, i) => { const what = TRACKS[i]; t.direction = 'sendrecv', what !== 'voice' && t.setCodecPreferences(codecs(what)), p.sends[what] = t.sender, void t.sender.replaceTrack(this.#on[what] ? (this.#mine[what] ?? null) : null); });
		this.#share();
	}
	#tell(p: Peer) { if (p.says.readyState === 'open') p.says.send(JSON.stringify(this.#on)); }
	#share() {
		const w = worth(this.#peers.size);
		for (const p of this.#peers.values()) for (const what of ['camera', 'screen'] as const) {
			const by = p.sends[what], how = by?.getParameters();
			if (!by || !how) continue;
			if (how.encodings?.[0]) Object.assign(how.encodings[0], what === 'camera' ? w : { maxBitrate: w.maxBitrate * 2 }), void by.setParameters(how).catch(() => {});
		}
	}

	// ---- what I show
	async #turn(what: Track, on: boolean) {
		if (on && this.#mine[what]?.readyState !== 'live') {
			try {
				const [t] = (what === 'screen' ? await navigator.mediaDevices.getDisplayMedia({ video: { frameRate: 30 }, audio: false }) : await navigator.mediaDevices.getUserMedia(what === 'voice' ? { audio: true } : { video: true })).getTracks();
				if (this.over) return t.stop();
				this.#mine[what] = t, t.contentHint = what === 'screen' ? 'detail' : what === 'camera' ? 'motion' : 'speech';
				t.onended = () => void this.#turn(what, false);
			} catch { return this.#shown(what === 'voice' ? 'Chrome isn’t allowed to hear you' : what === 'camera' ? 'Chrome isn’t allowed to see you' : ''); }
		}
		this.#on[what] = on;
		if (!on && what !== 'voice') this.#mine[what]?.stop(), (this.#mine[what] = undefined);   // its light goes out
		if (what === 'voice' && this.#mine.voice) this.#mine.voice.enabled = on;
		for (const p of this.#peers.values()) void p.sends[what]?.replaceTrack(on ? (this.#mine[what] ?? null) : null), this.#tell(p);
		this.#share(), this.#shown();
	}

	// ---- the screen
	#tile(of: string, more = ''): Tile {
		const at = document.createElement('div'), film = document.createElement('video');
		at.className = `one ${more}`, at.innerHTML = '<div class=face></div><div class=name></div>';
		film.autoplay = film.playsInline = true, film.muted = !of, at.prepend(film), this.#all.append(at);
		return { at, film };
	}
	async #named(t: Tile, user: string, me = false) {
		let of = this.#faces.get(user);
		if (!of) this.#faces.set(user, (of = (async () => {
			const c = ((await call('roomState', { roomId: this.room, type: 'm.room.member', stateKey: user }).catch(() => []))[0] ?? {}).content ?? {};
			const face = c.avatar_url && (await call('mxcThumbnail', { mxc: c.avatar_url, size: 192 }).then(({ data }) => URL.createObjectURL(data), () => undefined));
			return { name: c.displayname || user.slice(1).split(':')[0], face };
		})()));
		const { name, face } = await of, at = t.at.querySelector<HTMLElement>('.face')!;
		t.at.querySelector('.name')!.textContent = me ? 'You' : name;
		if (face) at.style.backgroundImage = `url(${face})`; else at.textContent = [...name][0]?.toUpperCase() ?? '';
	}
	#tiles(p: Peer) {
		const [voice, camera, screen] = p.pc.getTransceivers().map((t) => t.receiver.track);
		let face = p.tiles.get('face');
		if (!face) p.tiles.set('face', (face = this.#tile(name(p.who)))), void this.#named(face, p.who.user);
		if (!face.film.srcObject && voice) face.film.srcObject = new MediaStream([voice, camera]);
		face.at.classList.toggle('seen', !!p.shows.camera), face.at.querySelector('.name')!.classList.toggle('off', p.shows.voice === false);
		const had = p.tiles.get('screen');
		if (p.shows.screen && !had) { const t = this.#tile(name(p.who), 'whole seen'); t.film.srcObject = new MediaStream([screen]), p.tiles.set('screen', t), void this.#named(t, p.who.user); }
		else if (!p.shows.screen && had) had.at.remove(), p.tiles.delete('screen');
		this.#shown();
	}
	#shown(says?: string) {
		for (const what of TRACKS) this.#buttons[what].ariaPressed = String(this.#on[what]);
		if (this.#me) {
			const t = this.#on.screen ? this.#mine.screen : this.#mine.camera, film = this.#me.film, now = (film.srcObject as MediaStream | null)?.getTracks()[0];
			if (now !== t) film.srcObject = t ? new MediaStream([t]) : null;
			this.#me.at.classList.toggle('seen', !!t), this.#me.at.classList.toggle('whole', this.#on.screen), this.#me.at.classList.toggle('me', !this.#on.screen);
			this.#me.at.querySelector('.name')!.classList.toggle('off', !this.#on.voice);
		}
		const n = this.#all.children.length, all = [...this.#peers.values()];
		this.#all.style.gridTemplateColumns = `repeat(${n < 2 ? 1 : n < 5 ? 2 : n < 10 ? 3 : 4},minmax(0,1fr))`;
		this.#says.textContent = says ?? (!this.#own ? '' : !all.length ? 'Nobody else is here yet' : all.every((p) => p.pc.connectionState !== 'connected') ? 'Connecting…' : '');
	}
	#talks() {
		for (const p of this.#peers.values()) p.tiles.get('face')?.at.classList.toggle('talks', (p.pc.getTransceivers()[0]?.receiver.getSynchronizationSources()[0]?.audioLevel ?? 0) > 1 / 64);
	}
	/** For the tests: who is seen and heard. */
	async state() {
		return Promise.all([...this.#peers.values()].map(async (p) => {
			const all = [...(await p.pc.getStats()).values()], of = (kind: string) => all.filter((s) => s.type === 'inbound-rtp' && s.kind === kind).reduce((n, s) => n + s.bytesReceived, 0), pair = all.find((s) => s.type === 'candidate-pair' && s.nominated && s.state === 'succeeded');
			return { user: p.who.user, is: p.pc.connectionState, voice: of('audio'), pictures: of('video'), frames: all.filter((s) => s.type === 'inbound-rtp' && s.kind === 'video').map((s) => s.framesDecoded ?? 0), w: p.tiles.get('face')?.film.videoWidth, shows: p.shows, way: pair && all.find((s) => s.id === pair.localCandidateId)?.candidateType, codec: all.find((s) => s.type === 'codec' && s.mimeType.startsWith('video'))?.mimeType };
		}));
	}
}

export function calling(says: (room: string | null) => void) {
	let now: Call | undefined;
	addEventListener('pagehide', () => now?.leave());
	(globalThis as any).chatCall = () => now?.state();
	return {
		begins(room: string, _joins: boolean) {
			const was = now;
			was?.leave();
			if (was?.room === room) return;                             // the same button leaves it
			const c: Call = (now = new Call(room, () => { if (now === c) (now = undefined), says(null); }));
			says(room);
			c.begins().catch((e) => { console.warn('[call]', e), c.leave(); });
		},
		at(x: number, y: number, w: number, h: number, round: number) {
			if (now) Object.assign(now.at.style, { display: w > 0 ? 'flex' : 'none', left: `${x}px`, top: `${y}px`, width: `${w}px`, height: `${h}px`, borderRadius: `${round}px` });
		},
	};
}
