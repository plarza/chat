// Films by their tables, and the same with another wrapping: what is decoded, when it is shown and what is heard with it stay.
import { expect, test } from 'bun:test';
import { mkv } from '#lib/client/film/mkv.ts';
import { mp4, write } from '#lib/client/film/mp4.ts';
import { lasts, plain, type Track } from '#lib/client/film/track.ts';
import { ts } from '#lib/client/film/ts.ts';

const files = Object.fromEntries(await Promise.all(['portrait.mp4', 'portrait.mkv', 'portrait.m2ts'].map(async (name) => [name, new Blob([await Bun.file(`${import.meta.dir}/${name}`).arrayBuffer()])] as const))), at = (name: string) => files[name];
/** Each sample: its bytes, and when it is shown, in the film's own time. */
const samples = async (t: Track) => { const s = t.samples, out: [string, number][] = [], { from, wait } = t.shown[0]; for (let i = 0; i < s.count; i++) out.push([Bun.hash(await t.store.slice(s.at[i], s.at[i] + s.size[i]).arrayBuffer()).toString(36), Math.round(((s.pts[i] - from) / t.scale + wait) * 500)]); return out; };
const film = (await mp4(at('portrait.mp4')))!, [video, audio] = [film.tracks.find((t) => t.kind === 'video')!, film.tracks.find((t) => t.kind === 'audio')!];

test('an MP4 is what it is', () => {
	expect([video.is, video.width, video.height, audio.is, audio.rate]).toEqual(['avc', 90, 160, 'aac', 44100]);
	expect(video.codec).toMatch(/^avc1\.[0-9A-F]{6}$/), expect(plain(video.settings)).toBe(true), expect(lasts(video)).toBeCloseTo(2, 2);
});
test('written anew it has the same samples at the same moments, is all good, and is written so again', async () => {
	const out = write([video, audio]), again = (await mp4(out))!;
	expect(again.good).toBe(true);
	for (const [i, t] of [video, audio].entries()) expect(await samples(again.tracks[i])).toEqual(await samples(t));
	expect(Buffer.from(await write(again.tracks).arrayBuffer()).equals(Buffer.from(await out.arrayBuffer()))).toBe(true);
});
for (const [name, read] of [['portrait.mkv', mkv], ['portrait.m2ts', ts]] as const) test(`${name} has the same film in it`, async () => {
	const tracks = (await read(at(name)))!, of = (kind: string) => tracks.find((t) => t.kind === kind)!, back = (await mp4(write([of('video'), of('audio')])))!;
	const pictures = await samples(back.tracks[0]), sound = await samples(back.tracks[1]), first = (await samples(video))[0][1] - pictures[0][1];
	expect(pictures.length).toBe(video.samples.count), expect(back.tracks[0].settings?.slice(0, 4)).toEqual(video.settings!.slice(0, 4));
	expect(sound.map(([b]) => b)).toEqual((await samples(audio)).map(([b]) => b));
	for (const [i, [, when]] of (await samples(video)).entries()) expect(Math.abs(when - first - pictures[i][1])).toBeLessThanOrEqual(1);
	expect(Math.abs((await samples(audio))[9][1] - first - sound[9][1])).toBeLessThanOrEqual(1);
});
test('a file cut anywhere, or that is none, is no trouble', async () => {
	for (const name of ['portrait.mp4', 'portrait.mkv', 'portrait.m2ts']) for (let n = 0; n < at(name).size; n += 509) {
		const b = at(name).slice(0, n), tracks = (await mp4(b))?.tracks ?? (await mkv(b)) ?? (await ts(b)) ?? [];
		for (const t of tracks) for (let i = 0; i < t.samples.count; i++) expect(t.samples.at[i] + t.samples.size[i]).toBeLessThanOrEqual(t.store.size);
	}
});
