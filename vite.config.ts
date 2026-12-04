import adapter from '@sveltejs/adapter-static';
import { sveltekit } from '@sveltejs/kit/vite';
import tailwindcss from '@tailwindcss/vite';
import { defineConfig } from 'vite';
import { cp } from 'node:fs/promises';
import { fileURLToPath } from 'node:url';

const isolate = (req: { url?: string }, res: { setHeader(k: string, v: string): void }, next: () => void) => {
	if (req.url?.split('?')[0] === '/encode.html') res.setHeader('Document-Isolation-Policy', 'isolate-and-credentialless');
	next();
};

const elementCall = fileURLToPath(
	new URL('./node_modules/@element-hq/element-call-embedded/dist', import.meta.url)
);

export default defineConfig({
	plugins: [
		tailwindcss(),
		// A pure SPA: every route falls back to index.html.
		// Compression is scripts/precompress.mjs, which caches the large files between builds.
		sveltekit({ adapter: adapter({ fallback: 'index.html' }) }),
		{
			// Self-host Element Call: it runs as a widget in an iframe on our own origin.
			name: 'element-call',
			async buildStart() {
				// Less its source maps: 28 MB nobody but devtools asks for.
				await cp(elementCall, fileURLToPath(new URL('./static/element-call', import.meta.url)), {
					recursive: true,
					filter: (src) => !src.endsWith('.map')
				});
			}
		},
		{
			// Where videos are made AV1, isolated so SVT-AV1's threads have SharedArrayBuffer
			// (src/lib/client/video.ts). The front door sends the same header in production.
			name: 'encode-isolation',
			enforce: 'pre',
			configureServer: (server) => void server.middlewares.use(isolate),
			configurePreviewServer: (server) => void server.middlewares.use(isolate)
		}
	],
	resolve: {
		alias: {
			// The generated bindings import the uniffi runtime as @ubjs/core. sdk/build.sh vendors
			// the build that matches them (uniffi 0.32).
			'@ubjs/core': fileURLToPath(new URL('./src/lib/sdk/generated/ubjs-core/index.js', import.meta.url))
		}
	},
	worker: { format: 'es' },
	build: { target: 'es2024' },
	server: { port: 5280, strictPort: true },
	preview: { port: 5280 }
});
