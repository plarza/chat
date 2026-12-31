// Our AV1 encoder in Chrome: a film made anew by it, played back and measured. bun web/tests/film.ts FILM.mp4 [HANDS]; web/film/make.sh first.
import { join, resolve } from 'node:path';
import { Chrome } from './chrome.ts';
const film = resolve(process.argv[2]), hands = Number(process.argv[3] ?? 0), root = resolve(import.meta.dir, '../..'), out = join(root, 'web/build/film-test');
const page = `import { mp4, write } from '${root}/web/lib/client/film/mp4.ts'; import { pictures } from '${root}/web/lib/client/film/av1.ts';
self.onmessage = async ({ data: { file, hands } }) => { try {
	const t = (await mp4(file)).tracks.find((t) => t.kind === 'video'), since = performance.now(); let first = 0, order = true, next = 0;
	const made = await pictures(t, () => {}, new AbortController().signal, (b, at) => { first ||= performance.now() - since; order &&= at === next; next = at + b.length; }, hands || undefined), took = performance.now() - since;
	self.postMessage({ took, first, order, count: made.samples.count, had: t.samples.count, file: write([made]) });
} catch (e) { self.postMessage({ error: String(e?.stack ?? e) }); } };`;
await Bun.$`mkdir -p ${out}`.quiet();
await Bun.write(join(out, 'test.ts'), page);
const fixes = { name: 'beside it', setup: (b: any) => b.onLoad({ filter: /film\/av1\.ts$/ }, async ({ path }: { path: string }) => ({ contents: (await Bun.file(path).text()).replace("new URL('./av1.worker.ts', import.meta.url)", "new URL('av1.worker.js', self.location.href)"), loader: 'ts' })) };
const built = await Bun.build({ entrypoints: [join(out, 'test.ts'), join(root, 'web/lib/client/film/av1.worker.ts')], outdir: out, naming: '[name].js', plugins: [fixes as any] });
if (!built.success) throw new Error(built.logs.join('\n'));
const server = Bun.serve({ port: 0, hostname: '127.0.0.1', async fetch(r) {
	const at = new URL(r.url).pathname;
	if (at === '/') return new Response('<!doctype html><video muted></video>', { headers: { 'content-type': 'text/html' } });
	return new Response(Bun.file(at === '/film.mp4' ? film : at === '/film.wasm' ? join(root, 'web/build/film.wasm') : join(out, at)));
} });
const chrome = await Chrome.opens();
try {
	const tab = await (await chrome.person()).tab();
	tab.onthrows = (t) => console.error(t), tab.onsays = (t) => console.error(t);
	await tab.goes(`http://127.0.0.1:${server.port}/`);
	const said = await tab.run(async (hands: number) => {
		const file = await (await fetch('/film.mp4')).blob(), w = new Worker('/test.js', { type: 'module' });
		const d: any = await new Promise((yes, no) => { w.onmessage = (e) => yes(e.data), (w.onerror = (e) => no(new Error(e.message))), w.postMessage({ file, hands }); });
		if (d.error) return d;
		const v = document.querySelector('video')!;
		v.src = URL.createObjectURL(d.file);
		await new Promise((yes, no) => { v.onloadeddata = yes, (v.onerror = () => no(new Error(v.error!.message))); });
		const lasts = v.duration;
		await new Promise((yes) => { v.onseeked = yes, (v.currentTime = lasts * 0.8); });
		return { took: Math.round(d.took), first: Math.round(d.first), order: d.order, count: d.count, had: d.had, bytes: d.file.size, lasts, wide: v.videoWidth, high: v.videoHeight, cores: navigator.hardwareConcurrency };
	}, hands);
	console.log(JSON.stringify(said));
	if (said.error) process.exitCode = 1;
} finally { await chrome.closes(), server.stop(true); }
process.exit(process.exitCode ?? 0);
