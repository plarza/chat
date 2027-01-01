// Files, pictures, films, voices, sign-in and notifications for files.c: Chrome picks, decodes, plays, records and encodes; C says what of it is seen.
import { files } from './host.js';
import { compressible, encode, PHOTO_SIDE, renamed, type Encoded } from '#lib/client/image.ts';
import { says, strip, strippable, type Says } from '#lib/client/photo.ts';
import { compatibleVideo, measure } from '#lib/client/video.ts';
import { Ogg } from './ogg.ts';
import { call } from './engine.ts';

type Core = Record<string, any> & { memory: WebAssembly.Memory };
type At = { core: () => Core; text: (p: number) => string; wake: () => void; photoPut: (slot: number, source: any, w: number, h: number) => void };

const TYPES: Record<string, string> = { jpg: 'image/jpeg', jpeg: 'image/jpeg', png: 'image/png', gif: 'image/gif', webp: 'image/webp', avif: 'image/avif', heic: 'image/heic', svg: 'image/svg+xml', mp4: 'video/mp4', m4v: 'video/mp4', mov: 'video/quicktime', webm: 'video/webm', mkv: 'video/x-matroska', mp3: 'audio/mpeg', m4a: 'audio/mp4', ogg: 'audio/ogg', oga: 'audio/ogg', opus: 'audio/ogg', wav: 'audio/wav', flac: 'audio/flac', pdf: 'application/pdf', zip: 'application/zip', txt: 'text/plain', md: 'text/markdown', json: 'application/json', csv: 'text/csv', html: 'text/html' };
const typeOf = (name: string) => TYPES[name.split('.').pop()!.toLowerCase()] ?? 'application/octet-stream';
/** What C knows by a path: as the browser has it, never in C's memory. */
const held = new Map<string, File>();
const place = (() => { let n = 0; return (f: File) => { const path = `/tmp/in-${++n}/${f.name.replaceAll('/', ':') || 'file'}`; held.set(path, f); return path; }; })();
const clean = (path: string) => path.replace(/^\/+/, '');
const fileOf = (path: string) => held.get(path) ?? (files.has(clean(path)) ? new File([files.get(clean(path))], path.split('/').pop()!, { type: typeOf(path) }) : undefined);

const THUMB = 1024, KIND = { image: 0, video: 1, audio: 2, file: 3 } as const;
interface Attached { file: File; kind: keyof typeof KIND | 'voice'; still?: Encoded; small?: Promise<Encoded>; w?: number; h?: number }
const attached = new Map<string, Attached>();
const smaller = (a: Attached, type: 'avif' | 'jpeg' = 'avif') => (type === 'jpeg' ? encode(a.file, { maxSide: PHOTO_SIDE, type }) : (a.small ??= encode(a.file, { maxSide: PHOTO_SIDE, type })));
const sized = (w: number, h: number, side: number) => { const k = Math.min(1, side / Math.max(w, h)); return [Math.max(1, Math.round(w * k)), Math.max(1, Math.round(h * k))]; };
const thumbnail = async (source: CanvasImageSource, w: number, h: number): Promise<Encoded> => {
	const [width, height] = sized(w, h, THUMB), c = new OffscreenCanvas(width, height);
	c.getContext('2d')!.drawImage(source, 0, 0, width, height);
	return { data: await (await c.convertToBlob({ type: 'image/jpeg', quality: 0.7 })).arrayBuffer(), mimetype: 'image/jpeg', width, height };
};
const blur = async (b: Blob) => {
	const bmp = await createImageBitmap(b), [w, h] = sized(bmp.width, bmp.height, 32), c = new OffscreenCanvas(w, h).getContext('2d', { willReadFrequently: true })!;
	c.drawImage(bmp, 0, 0, w, h), bmp.close();
	return call('blurhash', { rgba: new Uint8Array(c.getImageData(0, 0, w, h).data), width: w, height: h });
};

export function host({ core, text, wake, photoPut }: At) {
	const memory = () => new Uint8Array(core().memory.buffer);
	const put = (b: Uint8Array) => { const p = core().web_alloc(Math.max(b.length, 1)); memory().set(b, p); return p; };
	const words = (s?: string | null) => (s === undefined || s === null ? 0 : put(new TextEncoder().encode(s + '\0')));
	/** C is told once nobody has its lock. */
	const tell = async (name: string, ...a: (string | number | boolean | null | undefined)[]) => {
		while (core().web_busy()) await new Promise((r) => setTimeout(r, 1));
		const all = a.map((x) => (typeof x === 'string' ? words(x) : x === null || x === undefined ? 0 : x)), out = core()[name](...all);
		a.forEach((x, i) => typeof x === 'string' && core().web_free(all[i]));
		wake();
		return out;
	};
	const said = (p: number) => (p ? text(p) : undefined);
	const problem = (e: unknown) => String((e as Error)?.message ?? e);

	// ---- a message's media, whole
	const whole = new Map<string, Promise<Blob>>();
	const media = (source: string, type?: string) => {
		const own = source.startsWith('attach:') ? attached.get(source.slice(7))?.file : undefined;
		if (own) return Promise.resolve(own as Blob);
		if (/^https?:/.test(source)) return fetch(source).then((r) => r.blob());
		let b = whole.get(source);
		if (!b) {
			whole.set(source, (b = call('media', { source }).then(({ data, mimetype }) => new Blob([data], { type: mimetype || type }))));
			b.catch(() => whole.delete(source));
			if (whole.size > 16) whole.delete(whole.keys().next().value!);
		}
		return b;
	};

	// ---- what is picked, dropped or pasted
	const pick = (most: number, photos: number, read: number) => {
		const field = Object.assign(document.createElement('input'), { type: 'file', multiple: most > 1, accept: photos ? (read ? 'image/*' : 'image/*,video/*') : '' });
		// On the page until it has answered: Chrome lets go of a field nobody holds, and what was picked with it.
		field.hidden = true, document.body.append(field);
		field.onchange = async () => {
			field.remove();
			const all = [...(field.files ?? [])].slice(0, most);
			for (const [i, f] of all.entries()) {
				const path = place(f);
				if (read) files.set(clean(path), new Uint8Array(await f.arrayBuffer()));   // C looks into it itself
				await tell('web_picked', path, f.name, i === all.length - 1);
			}
			if (!all.length) void tell('web_picked', null, null, 1);
		};
		field.oncancel = () => { field.remove(); void tell('web_picked', null, null, 1); };
		field.click();
	};
	const drops = async (all: Iterable<File>) => { for (const f of all) await tell('web_dropped', place(f)); };
	addEventListener('dragover', (e: DragEvent) => { if (e.dataTransfer?.types.includes('Files')) { e.preventDefault(); e.dataTransfer.dropEffect = 'copy'; void tell('web_drag', 1); } });
	addEventListener('dragleave', (e: DragEvent) => { if (!e.relatedTarget) void tell('web_drag', 0); });
	addEventListener('drop', (e: DragEvent) => { e.preventDefault(); void tell('web_drag', 0); void drops([...(e.dataTransfer?.files ?? [])]); });

	const attach = async (path: string, name: string, turn: number) => {
		const file = fileOf(path);
		if (!file || !file.size) return tell('web_attached', turn, null);
		const type = file.type && file.type !== 'application/octet-stream' ? file.type : typeOf(name), id = crypto.randomUUID().toUpperCase();
		const f = new File([file], name, { type }), a: Attached = { file: f, kind: /^(image|video|audio)\//.exec(type)?.[1] as 'image' ?? 'file' };
		const is: Record<string, unknown> = { id, name, mime: type, path, bytes: f.size };
		if (a.kind === 'image') {
			const bmp = await createImageBitmap(f, { imageOrientation: 'from-image' }).catch(() => undefined);
			if (!bmp) a.kind = 'file';                                // nothing here can draw it: it goes as a file
			else {
				[a.w, a.h] = [bmp.width, bmp.height], bmp.close();
				Object.assign(is, { w: a.w, h: a.h, moves: type === 'image/gif', strips: strippable(type) });
				if (compressible(type)) { const [w, h] = sized(a.w, a.h, PHOTO_SIDE); Object.assign(is, { small: renamed(name, 'avif'), smallW: w, smallH: h }); }
				const m = await says(f).catch((): Says => ({ facts: [], all: [] }));
				is.facts = m.facts, is.all = m.all, is.lat = m.latitude, is.lon = m.longitude;
			}
		} else if (a.kind === 'video') {
			const m = await measure(f, thumbnail).catch(() => ({}) as Awaited<ReturnType<typeof measure>>);
			a.still = m.thumbnail, [a.w, a.h] = [m.width, m.height];
			Object.assign(is, { w: m.width ?? 0, h: m.height ?? 0, lasts: m.durationMs ?? -1, small: renamed(name, 'mp4') });
		} else if (a.kind === 'audio') is.lasts = (await measure(f).catch(() => ({ durationMs: undefined }))).durationMs ?? -1;
		is.kind = KIND[a.kind as keyof typeof KIND];
		attached.set(id, a);
		return tell('web_attached', turn, JSON.stringify(is));
	};

	// In the order they were sent, one chat after itself.
	const chains = new Map<string, Promise<unknown>>();
	const send = async (id: string, json: string, how: number, limit: number) => {
		const a = attached.get(id), args = JSON.parse(json), f = a?.file ?? fileOf(args.path ?? '');
		if (!f) throw new Error('Couldn’t read the file');
		const kind = args.kind as string, original = !!(how & 1), bridged = !!(how & 4);
		let data: Blob = f, name = f.name, type = f.type, w = a?.w, h = a?.h, still = a?.still;
		if (kind === 'image' && !original && compressible(type)) {
			const small = await smaller(a!, bridged ? 'jpeg' : 'avif');
			if (small.data.byteLength < f.size || /hei[cf]/.test(type)) data = new Blob([small.data], { type: small.mimetype }), name = renamed(name, bridged || small.mimetype === 'image/jpeg' ? 'jpg' : 'avif'), type = small.mimetype, w = small.width, h = small.height;
		} else if (kind === 'image' && how & 2 && strippable(type)) {
			const bare = await strip(f).catch(() => undefined);
			if (!bare) throw new Error(`Couldn’t take the details out of ${f.name}`);   // it was asked not to say where it was taken
			data = bare;
		}
		else if (kind === 'video' && !original) {
			const made = await compatibleVideo(f, (part) => void tell('web_attach_at', id, part), limit || undefined).catch(() => undefined);
			if (made?.size) data = made, name = renamed(name, 'mp4'), type = 'video/mp4';
		}
		if (limit && data.size > limit) throw new Error(`${name} exceeds the server’s ${Math.round(limit / 1048576)} MB upload limit.`);
		if (kind === 'image' && Math.max(w ?? 0, h ?? 0) > THUMB && type !== 'image/gif') { const bmp = await createImageBitmap(data, { imageOrientation: 'from-image' }); still = await thumbnail(bmp, bmp.width, bmp.height), bmp.close(); }
		const look = still ? new Blob([still.data], { type: 'image/jpeg' }) : kind === 'image' ? data : undefined, blurred = look && (await blur(look).catch(() => undefined));
		if (await tell('web_attach_unwanted', id)) return;
		await call('sendAttachment', { ...args, filename: name, mimetype: type, width: w || undefined, height: h || undefined, blurhash: blurred, data, thumbnail: still && { data: new Blob([still.data]), mimetype: still.mimetype, width: still.width, height: still.height } });
	};

	// ---- films
	interface Film { video: HTMLVideoElement; url?: string; w: number; h: number; fresh: boolean; failed: boolean; slot: number }
	const films = new Map<number, Film>(), coming = new Map<string, Promise<Blob>>();
	let film_n = 0;
	const film_new = (at: number, loops: number, quiet: number) => {
		const path = text(at), video = Object.assign(document.createElement('video'), { loop: !!loops, muted: !!quiet, playsInline: true, preload: 'auto' }), f: Film = { video, w: 0, h: 0, fresh: false, failed: false, slot: 0 };
		films.set(++film_n, f);
		video.onloadedmetadata = () => { [f.w, f.h] = [video.videoWidth, video.videoHeight]; wake(); };
		video.onerror = () => { f.failed = true; wake(); };
		video.onplay = video.onpause = video.onended = video.onwaiting = video.onplaying = wake;
		const frame = () => { f.fresh = true; wake(); video.requestVideoFrameCallback(frame); };
		video.requestVideoFrameCallback(frame);
		video.onseeked = video.onloadeddata = () => { f.fresh = true; wake(); };
		const own = path.startsWith('attach:') ? attached.get(path.slice(7))?.file : fileOf(path);
		(coming.get(path) ?? (own ? Promise.resolve(own as Blob) : media(path))).then((b) => { if (films.has(film_n) || f.video) video.src = f.url = URL.createObjectURL(b); }, () => { f.failed = true; wake(); });
		return film_n;
	};
	const film_do = (n: number, what: number, to: number) => {
		const f = films.get(n);
		if (!f) return;
		if (what === 0) { f.video.pause(); f.video.removeAttribute('src'); f.video.load(); if (f.url) URL.revokeObjectURL(f.url); films.delete(n); }
		if (what === 1) to ? void f.video.play().catch(() => {}) : f.video.pause();
		if (what === 2) f.video.currentTime = to;
		if (what === 3) f.video.muted = !!to;
		if (what === 4) f.video.playbackRate = to;
	};

	// ---- voices
	let sound: HTMLAudioElement | undefined, sound_turn = 0;
	let mic: { stream: MediaStream; context: AudioContext; encoder: AudioEncoder; ogg: Ogg; heard: number } | undefined, wants_mic = false;
	const listens = async () => {
		wants_mic = true;
		const stream = await navigator.mediaDevices.getUserMedia({ audio: { channelCount: 1, echoCancellation: true, noiseSuppression: true, autoGainControl: true } }).catch(() => undefined);
		if (!stream) return void tell('web_heard', -1);
		if (!wants_mic) return stream.getTracks().forEach((t) => t.stop());
		const context = new AudioContext({ sampleRate: 48000 }), ogg = new Ogg(), encoder = new AudioEncoder({ output: (c) => { const b = new Uint8Array(c.byteLength); c.copyTo(b); ogg.packet(b); }, error: console.warn });
		encoder.configure({ codec: 'opus', sampleRate: 48000, numberOfChannels: 1, bitrate: 32000 });
		const code = 'registerProcessor("mic",class extends AudioWorkletProcessor{constructor(){super();this.b=new Float32Array(3000);this.n=0}process([i]){const s=i[0];if(s)for(const v of s){this.b[this.n++]=v;if(this.n===3000){this.port.postMessage(this.b.slice());this.n=0}}return true}})';
		await context.audioWorklet.addModule(URL.createObjectURL(new Blob([code], { type: 'text/javascript' })));
		const node = new AudioWorkletNode(context, 'mic', { numberOfOutputs: 0 }), me = { stream, context, encoder, ogg, heard: 0 };
		node.port.onmessage = ({ data }: MessageEvent<Float32Array<ArrayBuffer>>) => {                   // a sixteenth of a second
			if (mic !== me) return;
			encoder.encode(new AudioData({ format: 'f32-planar', sampleRate: 48000, numberOfChannels: 1, numberOfFrames: data.length, timestamp: (me.heard / 48000) * 1e6, data }));
			me.heard += data.length;
			let sum = 0;
			for (const v of data) sum += v * v;
			void tell('web_heard', Math.min(Math.max((10 * Math.log10(sum / data.length + 1e-12) + 50) / 44, 0), 1));   // from silence at -50 dB, as an ear has it
		};
		context.createMediaStreamSource(stream).connect(node);
		mic = me;
	};
	const listened = async (keep: boolean) => {
		wants_mic = false;
		const m = mic;
		mic = undefined;
		if (!m) return keep ? tell('web_mic', null, 0, 0) : undefined;
		m.stream.getTracks().forEach((t) => t.stop());
		if (keep) await m.encoder.flush();
		m.encoder.close(), void m.context.close();
		if (!keep) return;
		const file = new File([m.ogg.end(m.heard)], 'Voice message.ogg', { type: 'audio/ogg' }), path = place(file);
		await tell('web_mic', path, m.heard / 48000, file.size);
	};

	// ---- notifications: the worker says what is new, one tab shows it
	const may = () => (typeof Notification === 'undefined' || Notification.permission === 'denied' ? 0 : Notification.permission === 'granted' ? 1 : -1);
	const looks = () => { const p = core()?.web_on_screen(); return p ? text(p) : undefined; };
	const attention = () => void call('tabFocus', { focused: document.visibilityState === 'visible' && document.hasFocus(), roomId: looks() }).catch(() => {});
	for (const e of ['focus', 'blur', 'visibilitychange']) addEventListener(e, attention);
	setTimeout(attention, 1024);
	const notice = async (n: { tab?: string; roomId: string; title: string; body: string; icon?: string }, tab: string) => {
		if ((n.tab && n.tab !== tab) || may() !== 1) return;
		const icon = n.icon ? await call('mxcThumbnail', { mxc: n.icon, size: 96 }).then(({ data }) => URL.createObjectURL(data), () => undefined) : undefined;
		const note = new Notification(n.title, { body: n.body, icon, tag: n.roomId });
		note.onclick = () => { window.focus(); void tell('web_opened', n.roomId); note.close(); };
	};

	return {
		notice, drops, words,
		imports: {
			pick, notify_may: may,
			notify_ask: () => { if (may() === -1) addEventListener('pointerup', () => void Notification.requestPermission(), { once: true }); },   // Chrome only asks after a touch
			save: async (source: number, name: number, how: number) => {
				const s = text(source), b = await media(s).catch(() => undefined);
				if (!b) return void tell('web_say', 'Couldn’t download it');
				if (how === 1) {
					const bmp = await createImageBitmap(b), c = new OffscreenCanvas(bmp.width, bmp.height);
					c.getContext('2d')!.drawImage(bmp, 0, 0);
					return void navigator.clipboard.write([new ClipboardItem({ 'image/png': c.convertToBlob({ type: 'image/png' }) })]).catch(() => {});
				}
				const url = URL.createObjectURL(b), ext = b.type.split('/')[1]?.replace('jpeg', 'jpg') ?? '';
				Object.assign(document.createElement('a'), { href: url, download: said(name) || (ext ? `Chat.${ext}` : 'Chat') }).click();
				setTimeout(() => URL.revokeObjectURL(url), 60000);
			},
			sign_in: (url: number) => {
				const to = text(url), state = new URL(to).searchParams.get('state'), popup = window.open(to, 'oauth', 'popup,width=520,height=720'), channel = new BroadcastChannel('chat-oauth');
				const over = (callback?: string, why?: string) => { channel.close(); clearInterval(gone); void tell('web_signed_in', callback, why); };
				channel.onmessage = (e: MessageEvent<{ url: string }>) => { if (state && URL.parse(e.data?.url)?.searchParams.get('state') === state) over(e.data.url); };   // every tab hears every sign-in
				const gone = setInterval(() => { if (popup?.closed) setTimeout(() => over(), 512), clearInterval(gone); }, 512);
				if (!popup) over(undefined, 'Chrome blocked the sign-in window. Allow pop-ups for this page and try again');
			},
			find: async (key: number, what: number, w: number) => {
				const how = text(key), of = text(what);
				const b = await (how === 'attach' ? (() => { const a = attached.get(of); return a?.kind === 'image' ? a.file : a?.still && new Blob([a.still.data]); })() : how === 'file' ? (fileOf(of) ?? fetch(of.split('/').pop()!).then((r) => (r.ok ? r.blob() : undefined), () => undefined)) : fetch(of).then((r) => (r.ok ? r.blob() : undefined), () => undefined));
				const bytes = b && new Uint8Array(await b.arrayBuffer());
				core().web_found(w, bytes ? put(bytes) : 0, bytes?.length ?? 0), wake();
			},
			file_gone: (path: number) => { held.delete(text(path)); files.delete(clean(text(path))); },
			file_put: (path: number, at: number, n: number, mime: number) => { const p = text(path); held.set(p, new File([memory().slice(at, at + n)], p.split('/').pop()!, { type: said(mime) ?? typeOf(p) })); },
			mime: (name: number, to: number, size: number) => { const b = new TextEncoder().encode(typeOf(text(name))).slice(0, size - 1); memory().set(b, to); memory()[to + b.length] = 0; },
			media: (source: number, name: number, mime: number, turn: number) => { const called = said(name) || 'file', type = said(mime); media(text(source), type).then((b) => tell('web_media', turn, place(new File([b], called, { type: b.type || type })), null), (e) => tell('web_media', turn, null, problem(e))); },
			film_of: (key: number, source: number, mime: number) => { const k = text(key); coming.set(k, media(text(source), text(mime))); if (coming.size > 32) coming.delete(coming.keys().next().value!); },
			film_new, film_do,
			film_now: (n: number, out: number) => {
				const f = films.get(n), v = new DataView(core().memory.buffer), x = f?.video;
				v.setFloat64(out, x?.currentTime ?? 0, true), v.setFloat64(out + 8, x && Number.isFinite(x.duration) ? x.duration : 0, true);
				[x && !x.paused && !x.ended, x && x.readyState >= 2, x && !x.paused && x.readyState < 3, !x || f!.failed, x?.ended].forEach((is, i) => v.setInt32(out + 16 + i * 4, is ? 1 : 0, true));
				v.setInt32(out + 36, f?.w ?? 0, true), v.setInt32(out + 40, f?.h ?? 0, true);
			},
			film_frame: (n: number, slot: number) => {
				const f = films.get(n);
				if (!f || !slot || !f.w) return 0;
				if (f.fresh && f.video.readyState >= 2) photoPut(slot, f.video, f.w, f.h), f.fresh = false, f.slot = slot;
				return f.slot ? 1 : 0;
			},
			attach: (path: number, name: number, turn: number) => void attach(text(path), text(name), turn).catch(() => tell('web_attached', turn, null)),
			voice: (id: number, path: number) => { const f = fileOf(text(path)); if (f) attached.set(text(id), { file: f, kind: 'voice' }); },
			attach_do: (id: number, what: number) => {
				const is = text(id), a = attached.get(is);
				if (!what) return void setTimeout(() => attached.delete(is), 60000);   // it may be on its way out yet
				if (a) void smaller(a).then((s) => tell('web_attach_small', is, s.width, s.height, s.data.byteLength), () => {});
			},
			attach_send: (id: number, json: number, how: number, limit: number, turn: number) => {
				const is = text(id), said_ = text(json), { roomId, threadRoot } = JSON.parse(said_), chat = `${roomId}\n${threadRoot ?? ''}`;
				const goes = (chains.get(chat) ?? Promise.resolve()).then(() => send(is, said_, how, limit)).then(() => tell('web_attach_sent', turn, null), (e) => tell('web_attach_sent', turn, problem(e)));
				chains.set(chat, goes);
			},
			sound_load: (path: number, turn: number) => {
				const f = fileOf(text(path));
				if (sound) sound.pause(), URL.revokeObjectURL(sound.src);
				if (!f) return void tell('web_sound', turn, 0);
				const s = (sound = new Audio(URL.createObjectURL(f)));
				s.preservesPitch = true;
				s.onended = () => void tell('web_sound_ended', sound_turn);
				s.onerror = () => void tell('web_sound', turn, 0);
				s.onloadedmetadata = async () => {
					if (!Number.isFinite(s.duration)) await new Promise<void>((r) => { s.ondurationchange = () => Number.isFinite(s.duration) && r(); s.currentTime = 1e9; }).then(() => { s.currentTime = 0; });
					void tell('web_sound', turn, s.duration);
				};
			},
			sound: (on: number, at: number, speed: number, turn: number) => {
				sound_turn = turn;
				if (!sound) return;
				if (!on) return sound.pause();
				sound.playbackRate = speed, sound.currentTime = at, void sound.play().catch(() => {});
			},
			mic: (how: number) => void (how === 1 ? listens() : listened(how === 2)),
		},
	};
}
/** For C that waits: a request of its own, straight to where it goes. */
export const http = (core: () => Core, text: (p: number) => string) => async (url: number, length: number, status: number) => {
	const r = await fetch(text(url)).catch(() => undefined), b = r && new Uint8Array(await r.arrayBuffer().catch(() => new ArrayBuffer(0))), v = () => new DataView(core().memory.buffer);
	if (!r || !b) return 0;
	const p = core().web_alloc(Math.max(b.length, 1));
	new Uint8Array(core().memory.buffer).set(b, p);
	v().setUint32(length, b.length, true), v().setInt32(status, r.status, true);
	return p;
};
