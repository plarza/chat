// Brotli and gzip copies of the built site, for the file server to send as they are.
//
// The adapter could do this, but it compresses everything on every build, and nearly all of that
// time goes on a few large files that almost never change: the SDK's wasm (49 MB) and Element
// Call's. So large files are looked up by their contents in a cache first:
//
//   bun run compress   (after bun run build)
//     PRECOMPRESS_CACHE   directories to look in, separated by ':' (the Nix build passes one made
//                         ahead of time from just those files); new results go in the first
//                         writable one, node_modules/.cache/precompress by default.
//     PRECOMPRESS_LINK=1  a file found in a cache that holds it too is replaced, with its
//                         compressed copies, by links into the cache. The Nix build does this, so
//                         a build holds only what changed and a deploy copies megabytes, not 100.
//   bun scripts/precompress.mjs --seed <out> <file or directory>...
//     compress large files into <out>, and keep them there too, as a cache for later builds.

import { createHash } from 'node:crypto';
import { promises as fs, constants } from 'node:fs';
import path from 'node:path';
import { promisify } from 'node:util';
import zlib from 'node:zlib';

const brotli = promisify(zlib.brotliCompress);
const gzip = promisify(zlib.gzip);

/** What the adapter compressed, less source maps: they're only fetched by devtools. */
const COMPRESSIBLE = /\.(html|js|mjs|json|css|svg|xml|wasm|txt|wgsl|ttf)$/i;
/** Files at least this big go through the cache; smaller ones compress in milliseconds. */
const LARGE = 256 * 1024;

async function* walk(dir) {
	for (const entry of await fs.readdir(dir, { withFileTypes: true })) {
		const p = path.join(dir, entry.name);
		if (entry.isDirectory()) yield* walk(p);
		else if (entry.isFile() && COMPRESSIBLE.test(entry.name)) yield p;
	}
}

async function files(target) {
	const stat = await fs.stat(target);
	if (stat.isFile()) return [target];
	const out = [];
	for await (const f of walk(target)) out.push(f);
	return out;
}

async function compress(data) {
	const [br, gz] = await Promise.all([
		brotli(data, { params: { [zlib.constants.BROTLI_PARAM_QUALITY]: zlib.constants.BROTLI_MAX_QUALITY, [zlib.constants.BROTLI_PARAM_SIZE_HINT]: data.length } }),
		gzip(data, { level: zlib.constants.Z_BEST_COMPRESSION })
	]);
	return { br, gz };
}

const key = (data) => createHash('sha256').update(data).digest('hex');

async function writable(dir) {
	try {
		await fs.mkdir(dir, { recursive: true });
		await fs.access(dir, constants.W_OK);
		return true;
	} catch {
		return false;
	}
}

async function exists(p) {
	try {
		await fs.access(p);
		return true;
	} catch {
		return false;
	}
}

async function cached(dirs, k) {
	for (const dir of dirs) {
		try {
			const [br, gz] = await Promise.all([fs.readFile(path.join(dir, `${k}.br`)), fs.readFile(path.join(dir, `${k}.gz`))]);
			return { br, gz, dir };
		} catch {}
	}
}

/** Replaces `file` with a link to `target`. */
async function link(target, file) {
	await fs.rm(file, { force: true });
	await fs.symlink(path.resolve(target), file);
}

// The SPA fallback only preloads the layout. Fetch the main route's static
// dependencies in that same round trip. Leave all dynamic imports on demand.
async function preload(root) {
	const file = path.join(root, 'index.html');
	const manifest = '.svelte-kit/output/client/.vite/manifest.json';
	if (!await exists(file) || !await exists(manifest)) return;
	const assets = JSON.parse(await fs.readFile(manifest, 'utf8'));
	const page = Object.values(assets).find((v) => v.name === 'nodes/2');
	if (!page || !await exists(path.join(root, page.file))) return;
	const html = await fs.readFile(file, 'utf8');
	const added = new Set();
	function visit(entry) {
		if (!entry || added.has(entry.file) || html.includes(`href="/${entry.file}"`)) return;
		added.add(entry.file);
		for (const id of entry.imports ?? []) visit(assets[id]);
	}
	visit(page);
	if (!added.size) return;
	const links = [...added].map((name) => `<link href="/${name}" rel="modulepreload">`).join('');
	await fs.writeFile(file, html.replace('</head>', links + '</head>'));
}

async function site(root) {
	await preload(root);
	const dirs = (process.env.PRECOMPRESS_CACHE || 'node_modules/.cache/precompress').split(':').filter(Boolean);
	let store;
	for (const dir of dirs) if (await writable(dir)) {
		store = dir;
		break;
	}
	const linking = process.env.PRECOMPRESS_LINK === '1';
	let hits = 0;
	let made = 0;
	let linked = 0;
	const started = performance.now();
	await Promise.all(
		(await files(root)).map(async (file) => {
			const data = await fs.readFile(file);
			let out;
			if (data.length >= LARGE) {
				const k = key(data);
				out = await cached(dirs, k);
				if (out && linking && (await exists(path.join(out.dir, k)))) {
					hits++;
					linked++;
					const base = path.join(out.dir, k);
					await Promise.all([link(base, file), link(`${base}.br`, `${file}.br`), link(`${base}.gz`, `${file}.gz`)]);
					return;
				}
				if (out) hits++;
				else {
					out = await compress(data);
					made++;
					if (store) await Promise.all([fs.writeFile(path.join(store, `${k}.br`), out.br), fs.writeFile(path.join(store, `${k}.gz`), out.gz)]);
				}
			} else out = await compress(data);
			await Promise.all([fs.writeFile(`${file}.br`, out.br), fs.writeFile(`${file}.gz`, out.gz)]);
		})
	);
	console.log(`precompressed ${root} in ${Math.round(performance.now() - started)} ms (large files: ${hits} cached${linking ? `, ${linked} linked` : ''}, ${made} compressed)`);
}

async function seed(out, targets) {
	await fs.mkdir(out, { recursive: true });
	for (const target of targets)
		await Promise.all(
			(await files(target)).map(async (file) => {
				const data = await fs.readFile(file);
				if (data.length < LARGE) return;
				const { br, gz } = await compress(data);
				const k = key(data);
				await Promise.all([fs.writeFile(path.join(out, k), data), fs.writeFile(path.join(out, `${k}.br`), br), fs.writeFile(path.join(out, `${k}.gz`), gz)]);
			})
		);
}

const [first, ...rest] = process.argv.slice(2);
if (first === '--seed') await seed(rest[0], rest.slice(1));
else await site(first ?? 'build');
