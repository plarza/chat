// Opus in Ogg, as other Matrix clients send a voice message (RFC 7845): 48 kHz, one channel, 20 ms a packet, a second a page.
const TABLE = Uint32Array.from({ length: 256 }, (_, i) => { let r = i << 24; for (let k = 0; k < 8; k++) r = (r << 1) ^ (r & 0x80000000 ? 0x04c11db7 : 0); return r >>> 0; });
const sum = (all: Uint8Array[]) => { let c = 0; for (const b of all) for (const v of b) c = ((c << 8) ^ TABLE[((c >>> 24) ^ v) & 255]) >>> 0; return c; };
const BEFORE = 312, FRAME = 960, PACKETS = 50;                // what comes out ahead of the first sound: libopus's own

export class Ogg {
	#serial = crypto.getRandomValues(new Uint32Array(1))[0];
	#pages: Uint8Array[] = [];
	#packets: Uint8Array[] = [];
	#page = 0;
	#written = 0;
	constructor() {
		const head = new Uint8Array(19), v = new DataView(head.buffer), tags = new Uint8Array(20);
		head.set(new TextEncoder().encode('OpusHead')), head[8] = 1, head[9] = 1, v.setUint16(10, BEFORE, true), v.setUint32(12, 48000, true);
		tags.set(new TextEncoder().encode('OpusTags')), tags[8] = 4, tags.set(new TextEncoder().encode('chat'), 12);
		this.#packets.push(head), this.#close(2, 0), this.#packets.push(tags), this.#close(0, 0);
	}
	#close(flags: number, at: number) {
		const sizes = this.#packets.flatMap((p) => [...new Array(Math.floor(p.length / 255)).fill(255), p.length % 255]), h = new Uint8Array(27 + sizes.length), v = new DataView(h.buffer);
		h.set(new TextEncoder().encode('OggS')), h[5] = flags, v.setBigUint64(6, BigInt(at), true), v.setUint32(14, this.#serial, true), v.setUint32(18, this.#page++, true), h[26] = sizes.length, h.set(sizes, 27);
		v.setUint32(22, sum([h, ...this.#packets]), true);
		this.#pages.push(h, ...this.#packets), this.#packets = [];
	}
	packet(p: Uint8Array) {
		if (this.#packets.length === PACKETS) this.#close(0, this.#written);   // not sooner: the last page is told apart from the others
		this.#packets.push(p), this.#written += FRAME;
	}
	/** All of it; `heard`: how many samples of it count. */
	end(heard: number) {
		this.#close(4, Math.min(heard + BEFORE, this.#written));
		return new Blob(this.#pages as BlobPart[], { type: 'audio/ogg' });
	}
}
