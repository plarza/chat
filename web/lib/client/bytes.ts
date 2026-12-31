// Numbers and words out of a file nobody vouches for.

/** Some of a file. Beyond its end there are zeros. */
export class Bytes {
	readonly view: DataView<ArrayBuffer>;
	constructor(readonly all: Uint8Array<ArrayBuffer>, public little = false) { this.view = new DataView(all.buffer, all.byteOffset, all.length); }
	get length() { return this.all.length; }
	in = (at: number, n: number) => at >= 0 && at + n <= this.length;
	u8 = (at: number) => this.all[at] ?? 0;
	u16 = (at: number) => (this.in(at, 2) ? this.view.getUint16(at, this.little) : 0);
	u32 = (at: number) => (this.in(at, 4) ? this.view.getUint32(at, this.little) : 0);
	i32 = (at: number) => this.u32(at) | 0;
	/** A number of so many bytes: 0, 1, 2, 4 or 8. */
	un = (at: number, n: number) => (n === 8 ? this.u32(at) * 2 ** 32 + this.u32(at + 4) : n === 4 ? this.u32(at) : n === 2 ? this.u16(at) : n ? this.u8(at) : 0);
	part = (at: number, n: number) => this.all.subarray(Math.min(Math.max(at, 0), this.length), Math.min(Math.max(at + n, 0), this.length));
	name = (at: number, n = 4) => String.fromCharCode(...this.part(at, n));
}
/** Nothing that describes a file is longer: no EXIF, no XMP, no codec's settings. */
export const MOST = 1 << 20;
const HEAD = 65536;
export const bytes = async (b: Blob, at: number, n: number, little = false) => new Bytes(new Uint8Array(await b.slice(at, at + n).arrayBuffer()), little);
/** The file by pieces: what lies in the one it has is there at once. */
export type Read = (at: number, n: number) => Promise<Bytes>;
export const reads = (b: Blob, most = HEAD): Read => {
	let from = 0, has: Bytes | undefined;
	return async (at: number, n: number) => {
		n = Math.max(Math.min(n, b.size - at), 0);
		if (!has || at < from || at + n > from + has.length) has = await bytes(b, (from = at), Math.max(n, most));
		return new Bytes(has.part(at - from, n) as Uint8Array<ArrayBuffer>);
	};
};
