// The conversion itself (mediabunny): upright, at most 1080p on its short side, as AV1 in MP4 with
// its sound, by whichever AV1 encoder mediabunny has where it runs. video.ts decides where that is.

import { ALL_FORMATS, BlobSource, BufferTarget, canEncodeVideo, Conversion, getFirstEncodableAudioCodec, Input, Mp4OutputFormat, Output, Quality } from 'mediabunny';

export interface MadeVideo {
	data: ArrayBuffer;
	mimetype: 'video/mp4';
	width: number;
	height: number;
	duration: number;
}

/** The short side, at most: 1080p either way up. */
export const SHORT_SIDE = 1080;

let able: Promise<boolean> | undefined;
/** Whether this browser can encode AV1 at 1080p. */
export const canAV1 = () => (able ??= canEncodeVideo('av1', { width: 1920, height: 1080 }).catch(() => false));

/** The conversion itself, by whichever AV1 encoder mediabunny has here. */
export async function convert(file: Blob, onProgress?: (p: number) => void): Promise<MadeVideo | undefined> {
	if (!(await canAV1())) return undefined;
	const input = new Input({ formats: ALL_FORMATS, source: new BlobSource(file) });
	const track = await input.getPrimaryVideoTrack();
	if (!track) return undefined;
	const w = await track.getDisplayWidth();
	const h = await track.getDisplayHeight();
	const scale = Math.min(1, SHORT_SIDE / Math.min(w, h));
	// Even sides, as 4:2:0 needs.
	const width = Math.round((w * scale) / 2) * 2;
	const height = Math.round((h * scale) / 2) * 2;
	const output = new Output({ format: new Mp4OutputFormat({ fastStart: 'in-memory' }), target: new BufferTarget() });
	const audio = await getFirstEncodableAudioCodec(['aac', 'opus']);
	const conversion = await Conversion.init({
		input,
		output,
		video: { codec: 'av1', width, height, fit: 'fill', quality: new Quality('medium'), forceTranscode: true },
		// The sound as it is when MP4 can hold it; otherwise whichever this browser can encode.
		audio: audio ? { codec: audio } : { discard: true }
	});
	if (!conversion.isValid) return undefined;
	if (onProgress) conversion.onProgress = onProgress;
	await conversion.execute();
	const data = output.target.buffer;
	if (!data) return undefined;
	return { data, mimetype: 'video/mp4', width, height, duration: await input.computeDuration() };
}
