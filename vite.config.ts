import adapter from '@sveltejs/adapter-static';
import { sveltekit } from '@sveltejs/kit/vite';
import tailwindcss from '@tailwindcss/vite';
import { defineConfig } from 'vite';
import { cp } from 'node:fs/promises';
import { fileURLToPath } from 'node:url';

const elementCall = fileURLToPath(
	new URL('./node_modules/@element-hq/element-call-embedded/dist', import.meta.url)
);

export default defineConfig({
	plugins: [
		tailwindcss(),
		// A pure SPA: every route falls back to index.html.
		// Compression is scripts/precompress.mjs, which caches the large files between builds.
		// No service worker: src/service-worker.ts only removes the one that shipped briefly.
		sveltekit({ adapter: adapter({ fallback: 'index.html' }), serviceWorker: { register: false } }),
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
