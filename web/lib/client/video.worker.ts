// A film as one that plays everywhere and at once: MP4 with H.264 and AAC, its tables before its pictures, and nothing in it of where it was taken. One that is that
// already goes as it is; one that only needs another wrapping gets it without being read; and only the rest is made anew.
import { pictures, sound, straight } from './film/convert.ts';
import * as av1 from './film/av1.ts';
import { mkv } from './film/mkv.ts';
import { mp4, write } from './film/mp4.ts';
import { lasts, plain, type Track } from './film/track.ts';
import { ts } from './film/ts.ts';

/** Whether films go as AV1, by our own encoder: both apps switch at once. */
const AV1 = false;
/** H.264 that is no larger than AV1 of the same would be stays as it is. */
const lean = (t: Track) => (t.samples.bytes * 8) / Math.max(lasts(t), 1e-3) < 1.5e6 * ((t.width * t.height) / (1920 * 1080)) ** 0.95;

async function film(file: File, max: number | undefined, told: (part: number) => void): Promise<Blob | 'compatible' | undefined> {
	const own = await mp4(file), tracks = own?.tracks ?? (await mkv(file)) ?? (await ts(file)), video = tracks?.find((t) => t.kind === 'video'), audio = tracks?.find((t) => t.kind === 'audio');
	if (!video) return;
	const small = max !== undefined && file.size > max, keeps = !small && video.is === 'avc' && plain(video.settings) && (!AV1 || lean(video)), hears = !audio || (audio.is === 'aac' && !!audio.settings);
	if (own?.good && keeps && hears && file.type === 'video/mp4') return 'compatible';
	if ((!keeps && !straight(video)) || (!hears && !straight(audio!))) return;
	const seconds = lasts(video), at = [keeps ? 1 : 0, hears ? 1 : 0], gone = new AbortController(), says = (i: number, weight: number) => (part: number) => { at[i] = part; told(at[0] * (1 - weight) + at[1] * weight); };
	let rate: number | undefined;
	if (small) {
		// What is left beside the sound and the tables, with room for a moment that needs more.
		const left = Math.floor((0.85 * max * 8) / seconds - (audio ? (hears ? (audio.samples.bytes * 8) / Math.max(lasts(audio), 1) : 160000) : 0));
		if (!(left > 0)) return;
		const k = Math.min(1, 1080 / Math.min(video.wide, video.height), 1920 / Math.max(video.wide, video.height));
		rate = Math.min(left, video.wide * video.height * k * k * 5);
	}
	const stop = <T>(p: Promise<T | undefined>) => p.then((t) => (t ?? gone.abort(), t), (e) => { gone.abort(); throw e; });
	const made = await Promise.all([keeps ? video : stop(AV1 && !small ? av1.pictures(video, says(0, 0.05), gone.signal) : pictures(video, rate, says(0, keeps ? 1 : 0.05), gone.signal)), hears ? audio : stop(sound(audio!, says(1, keeps ? 1 : 0.05), gone.signal))]);
	if (!made[0] || (audio && !made[1])) return;
	return write(made.filter((t) => !!t));
}

self.onmessage = async ({ data: { file, max } }: MessageEvent<{ file: File; max?: number }>) => {
	let percent = -1, at = 0;
	const told = (part: number) => { const p = Math.floor(part * 100); if (p <= percent && performance.now() - at < 5000) return; percent = p, at = performance.now(), self.postMessage({ progress: part }); };
	try {
		const made = await film(file, max, told);
		self.postMessage(made === 'compatible' ? { compatible: true } : { data: made });
	} catch (error) { self.postMessage({ error: String(error) }); }
};
