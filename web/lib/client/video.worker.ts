// A worker can probe multiple compatible files. After a conversion the caller
// terminates it to release the codec and muxer buffers.
import { ALL_FORMATS, BlobSource, BufferTarget, Conversion, Input, MP4, Mp4OutputFormat, Output, Quality } from 'mediabunny';

async function mp4(file: File, max?: number) {
	const input = new Input({ formats: ALL_FORMATS, source: new BlobSource(file) });
	try {
		const video = await input.getPrimaryVideoTrack();
		if (!video) return;
		const audio = await input.getPrimaryAudioTrack();
		const avc = (await video.getCodec()) === 'avc';
		const aac = !audio || (await audio.getCodec()) === 'aac';
		const shrink = max !== undefined && file.size > max;
		if (!shrink && avc && aac && (await input.getFormat()) === MP4 && file.type === 'video/mp4') return 'compatible';

		// Copy compatible tracks, including AAC on browsers without an AAC encoder.
		const output = new Output({ format: new Mp4OutputFormat({ fastStart: 'in-memory' }), target: new BufferTarget() });
		const w = await video.getDisplayWidth();
		const h = await video.getDisplayHeight();
		const scale = Math.min(1, 1080 / Math.min(w, h), 1920 / Math.max(w, h));
		const even = (v: number) => Math.max(2, Math.round(v * scale / 2) * 2);
		let quality = new Quality('medium');
		if (shrink) {
			// Reserve space for audio, mux overhead and variable-rate peaks. Keep the
			// source frame cadence and avoid spending a 1080p bitrate on small clips.
			const seconds = await input.computeDuration();
			const audioRate = audio ? (aac && await audio.getAverageBitrate()) || 192_000 : 0;
			const budget = Math.floor(0.85 * max * 8 / seconds - audioRate);
			if (!Number.isFinite(budget) || budget <= 0) return;
			quality = new Quality({ bitrate: Math.min(budget, even(w) * even(h) * 5) });
		}
		const conversion = await Conversion.init({
			input, output, tracks: 'primary',
			video: avc && !shrink ? { codec: 'avc' } : { codec: 'avc', width: even(w), height: even(h), fit: 'fill', quality },
			audio: { codec: 'aac' }
		});
		if (!conversion.isValid || !conversion.utilizedTracks.includes(video) || (audio && !conversion.utilizedTracks.includes(audio))) return;
		let last = -1;
		let at = 0;
		conversion.onProgress = (progress) => {
			const percent = Math.floor(progress * 100);
			if (percent === last && performance.now() - at < 5000) return;
			last = percent;
			at = performance.now();
			self.postMessage({ progress });
		};
		await conversion.execute();
		return output.target.buffer;
	} finally {
		input.dispose();
	}
}

self.onmessage = async ({ data: { file, max } }: MessageEvent<{ file: File; max?: number }>) => {
	try {
		const data = await mp4(file, max);
		if (data === 'compatible') self.postMessage({ compatible: true });
		else self.postMessage({ data }, { transfer: data ? [data] : [] });
	} catch (error) {
		self.postMessage({ error: String(error) });
	}
};
