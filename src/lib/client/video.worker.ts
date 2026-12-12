// One conversion per worker. Terminating it releases codecs and buffers even after a stall.
import { ALL_FORMATS, BlobSource, BufferTarget, Conversion, Input, MP4, Mp4OutputFormat, Output, Quality } from 'mediabunny';

async function mp4(file: File) {
	const input = new Input({ formats: ALL_FORMATS, source: new BlobSource(file) });
	try {
		const video = await input.getPrimaryVideoTrack();
		if (!video) return;
		const audio = await input.getPrimaryAudioTrack();
		const avc = (await video.getCodec()) === 'avc';
		const aac = !audio || (await audio.getCodec()) === 'aac';
		if (avc && aac && (await input.getFormat()) === MP4 && file.type === 'video/mp4') return;

		// Copy compatible tracks, including AAC on browsers without an AAC encoder.
		const output = new Output({ format: new Mp4OutputFormat({ fastStart: 'in-memory' }), target: new BufferTarget() });
		const w = await video.getDisplayWidth();
		const h = await video.getDisplayHeight();
		const scale = Math.min(1, 1080 / Math.min(w, h), 1920 / Math.max(w, h));
		const even = (v: number) => Math.max(2, Math.round(v * scale / 2) * 2);
		const conversion = await Conversion.init({
			input, output, tracks: 'primary',
			video: avc ? { codec: 'avc' } : { codec: 'avc', width: even(w), height: even(h), fit: 'fill', quality: new Quality('medium') },
			audio: { codec: 'aac' }
		});
		if (!conversion.isValid || !conversion.utilizedTracks.includes(video) || (audio && !conversion.utilizedTracks.includes(audio))) return;
		conversion.onProgress = (progress) => self.postMessage({ progress });
		await conversion.execute();
		return output.target.buffer;
	} finally {
		input.dispose();
	}
}

self.onmessage = async ({ data: file }: MessageEvent<File>) => {
	try {
		const data = await mp4(file);
		self.postMessage({ data }, { transfer: data ? [data] : [] });
	} catch (error) {
		self.postMessage({ error: String(error) });
	}
};
