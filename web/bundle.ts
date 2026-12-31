// The page's own part and the engine's worker, each as one file: bun web/bundle.ts OUT [fake]
import { join, resolve } from 'node:path';
const out = resolve(process.argv[2]), root = resolve(import.meta.dir, '..'), fake = process.argv[3] === 'fake';
const made = await Bun.build({
	entrypoints: [join(root, 'web/page.ts'), ...(fake ? [] : [join(root, 'src/lib/worker/index.ts')]), join(root, 'src/lib/client/avif.worker.ts'), join(root, 'src/lib/client/video.worker.ts')],
	define: { FAKE: String(fake) },
	outdir: out, target: 'browser', format: 'esm', minify: true, naming: '[name].js',
	plugins: [{ name: 'workers beside it', setup: (b) => b.onLoad({ filter: /client\/(image|video)\.ts$/ }, async ({ path }) => ({ contents: (await Bun.file(path).text()).replace(/new URL\('\.\/(\w+\.worker)\.ts', import\.meta\.url\)/g, "new URL('$1.js', document.baseURI)"), loader: 'ts' })) }, { name: 'the engine in C', setup: (b) => {
		b.onResolve({ filter: /^#lib\/core\/core\.js$/ }, () => ({ path: join(root, 'web/core.ts') }));
		// Its rows are as C reads them on the phone: text is placed by bytes, not by JavaScript's units.
		b.onLoad({ filter: /store\/web\/src\/rows\.ts$/ }, async ({ path }) => {
			const s = await Bun.file(path).text(), from = s.indexOf('this.#whole ??='), to = s.indexOf('\n\t}', from);
			return { contents: `${s.slice(0, from)}const at = this.#at + this.#text + this.#view.getUint32(this.#cells + i * 8, true);\n\t\treturn decoder.decode(new Uint8Array(this.#view.buffer, at, this.#view.getUint32(this.#cells + i * 8 + 4, true)));${s.slice(to)}`, loader: 'ts' };
		});
	} }, { name: 'wasm beside it', setup: (b) => { b.onResolve({ filter: /\.wasm\?url$/ }, () => ({ path: 'core', namespace: 'beside' })); b.onLoad({ filter: /.*/, namespace: 'beside' }, () => ({ contents: 'export default new URL("core.wasm", self.location.href).href', loader: 'js' })); } }],
});
if (!made.success) { console.error(made.logs.map(String).join('\n')); process.exit(1); }
await Bun.$`mv ${join(out, 'page.js')} ${join(out, 'host.js')}`;
if (!fake) await Bun.$`mv ${join(out, 'index.js')} ${join(out, 'worker.js')} && cp ${join(root, 'web/build/core.wasm')} ${join(out, 'core.wasm')}`.quiet();
await Bun.$`cp ${join(root, 'node_modules/@jsquash/avif/codec/enc/avif_enc.wasm')} ${out}/`.quiet();
