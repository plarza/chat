import adapter from '@sveltejs/adapter-static';
import { sveltekit } from '@sveltejs/kit/vite';
import tailwindcss from '@tailwindcss/vite';
import { defineConfig } from 'vite';
import { readFileSync } from 'node:fs';
import { cp } from 'node:fs/promises';
import { fileURLToPath } from 'node:url';

const elementCall = fileURLToPath(
	new URL('./node_modules/@element-hq/element-call-embedded/dist', import.meta.url)
);

// Keep one screen of real buttons in the app. The remainder of the catalogue,
// search terms and word vectors can arrive after the first interaction.
const emojiData = (file: string) => JSON.parse(readFileSync(
	new URL('./node_modules/emojibase-data/en/' + file + '.json', import.meta.url), 'utf8'
));
const shortcodes = emojiData('shortcodes/github');
const firstPage = (emojiData('compact') as { unicode: string; label: string; group?: number; hexcode: string }[])
	.filter((entry) => entry.group === 0)
	.slice(0, 96)
	.map(({ unicode, label, hexcode }) => [unicode, label, [shortcodes[hexcode]].flat().filter(Boolean)]);

export default defineConfig({
	define: { __CHAT_FIRST_EMOJI__: JSON.stringify(firstPage) },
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
		}
	],
	// These workers load on first use. Discovering their dependencies then would reload
	// the page in the middle of sending a file on a fresh dev server.
	optimizeDeps: { include: ['@jsquash/avif/encode.js', '@jsquash/avif/decode.js', 'mediabunny'] },
	worker: { format: 'es' },
	build: { target: 'es2024' },
	server: { port: 5280, strictPort: true },
	preview: { port: 5280 }
});
