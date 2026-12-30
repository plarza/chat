// The page's own part and the engine's worker, each as one file: bun web/bundle.ts OUT [fake]
import { join, resolve } from 'node:path';
const out = resolve(process.argv[2]), root = resolve(import.meta.dir, '..'), fake = process.argv[3] === 'fake';
const made = await Bun.build({
	entrypoints: [join(root, 'web/page.ts'), ...(fake ? [] : [join(root, 'src/lib/worker/index.ts')]), join(root, 'src/lib/client/avif.worker.ts'), join(root, 'src/lib/client/video.worker.ts')],
	define: { FAKE: String(fake) },
	outdir: out, target: 'browser', format: 'esm', minify: true, naming: '[name].js',
	plugins: [{ name: 'workers beside it', setup: (b) => b.onLoad({ filter: /client\/(image|video)\.ts$/ }, async ({ path }) => ({ contents: (await Bun.file(path).text()).replace(/new URL\('\.\/(\w+\.worker)\.ts', import\.meta\.url\)/g, "new URL('$1.js', document.baseURI)"), loader: 'ts' })) }, { name: 'wasm beside it', setup: (b) => { b.onResolve({ filter: /\.wasm\?url$/ }, () => ({ path: 'core', namespace: 'beside' })); b.onLoad({ filter: /.*/, namespace: 'beside' }, () => ({ contents: 'export default new URL("core.wasm", self.location.href).href', loader: 'js' })); } }],
});
if (!made.success) { console.error(made.logs.map(String).join('\n')); process.exit(1); }
await Bun.$`mv ${join(out, 'page.js')} ${join(out, 'host.js')}`;
if (!fake) await Bun.$`mv ${join(out, 'index.js')} ${join(out, 'worker.js')} && cp ${join(root, 'src/lib/core/core_bg.wasm')} ${join(out, 'core.wasm')}`.quiet();
await Bun.$`cp ${join(root, 'node_modules/@jsquash/avif/codec/enc/avif_enc.wasm')} ${out}/`.quiet();
