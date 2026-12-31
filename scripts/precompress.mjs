// Brotli and gzip copies of the built site, for the file server to send as they are: bun scripts/precompress.mjs build.
// Large files are kept by what is in them (node_modules/.cache/precompress), so a release compresses only what changed.
import { createHash } from 'node:crypto';
import { promises as fs } from 'node:fs';
import path from 'node:path';
import { promisify } from 'node:util';
import zlib from 'node:zlib';

const root = process.argv[2] ?? 'build', kept = 'node_modules/.cache/precompress', LARGE = 1 << 18, started = performance.now();
const { BROTLI_PARAM_QUALITY, BROTLI_MAX_QUALITY, BROTLI_PARAM_SIZE_HINT, Z_BEST_COMPRESSION } = zlib.constants;
const ways = {
	br: (data) => promisify(zlib.brotliCompress)(data, { params: { [BROTLI_PARAM_QUALITY]: BROTLI_MAX_QUALITY, [BROTLI_PARAM_SIZE_HINT]: data.length } }),
	gz: (data) => promisify(zlib.gzip)(data, { level: Z_BEST_COMPRESSION })
};
await fs.mkdir(kept, { recursive: true });
const files = (await fs.readdir(root, { recursive: true })).filter((f) => /\.(html|js|css|svg|json|wasm|wgsl|ttf|txt)$/.test(f)).map((f) => path.join(root, f));
let made = 0;
await Promise.all(files.map(async (file) => {
	const data = await fs.readFile(file), at = data.length >= LARGE && path.join(kept, createHash('sha256').update(data).digest('hex'));
	await Promise.all(Object.entries(ways).map(async ([kind, way]) => {
		let out = at && (await fs.readFile(`${at}.${kind}`).catch(() => undefined));
		if (!out) {
			out = await way(data), made += at ? 1 : 0;
			// Under its name only once it is whole.
			if (at) await fs.writeFile(`${at}.${kind}.${process.pid}`, out), await fs.rename(`${at}.${kind}.${process.pid}`, `${at}.${kind}`);
		}
		await fs.writeFile(`${file}.${kind}`, out);
	}));
}));
console.log(`${files.length} files compressed in ${Math.round(performance.now() - started)} ms, ${made} large ones anew`);
