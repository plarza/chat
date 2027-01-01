// Somebody at the app in Chrome: what stands on their screen, and their mouse and keyboard on it. For real.ts and pictures.ts.
import { join } from 'node:path';
import type { Tab } from './chrome';
import { PASSWORD } from '../../ios/tests/real';

/** Where pictures of it go, if anywhere. */
export const keep = process.argv[2];
let bad = 0, shots = 0;
const began = Date.now();
export const so = (is: unknown, what: string) => (console.log(`${is ? '✓' : '✗'} ${what}  ${((Date.now() - began) / 1000).toFixed(1)} s`), is || bad++, !!is);
export const wrong = () => bad;
/** The site, built already, for a browser. */
export const serve = (root: string) => Bun.serve({ port: 0, async fetch(r) { const p = new URL(r.url).pathname, f = Bun.file(join(root, p === '/' ? 'index.html' : decodeURIComponent(p))); return (await f.exists()) ? new Response(f) : new Response('', { status: 404 }); } });
/** Files dropped on the window. */
export const drop = (s: Screen, name: string, type: string, bytes: Uint8Array) => s.p.run(({ name, type, b }) => { const d = new DataTransfer(); d.items.add(new File([Uint8Array.from(atob(b), (c) => c.charCodeAt(0))], name, { type })); for (const t of ['dragover', 'drop']) dispatchEvent(new DragEvent(t, { dataTransfer: d, bubbles: true, cancelable: true })); }, { name, type, b: Buffer.from(bytes).toString('base64') });

export type Hot = { name: string; x: number; y: number; w: number; h: number };
export class Screen {
	readonly says: string[] = [];
	constructor(readonly p: Tab, readonly who: string) {
		p.onsays = (m) => { this.says.push(m); if (!/404|DevTools/.test(m)) console.log(`  [${who}]`, m.slice(0, 300)); };
		p.onthrows = (e) => console.log(`  [${who}] threw`, e.slice(0, 600));
	}
	hots = () => this.p.run(() => ((globalThis as any).touchable?.() ?? []).filter((h: any) => h.what !== 9190)) as Promise<Hot[]>;   // but headings
	/** `from`: that far right at least: 320 is past the list of chats. */
	async sees(what: string | RegExp, ms = 8192, from = 0): Promise<Hot | undefined> {
		for (const until = Date.now() + ms; ; await Bun.sleep(32)) {
			const h = (await this.hots()).find((h) => (typeof what === 'string' ? h.name.includes(what) : what.test(h.name)) && h.x >= from);
			if (h || Date.now() > until) return h;
		}
	}
	async click(what: string | RegExp) {
		const h = await this.sees(what);
		if (!h) return so(false, `${this.who}: nothing called ${what} to click on`);
		await this.p.click(h.x + h.w / 2, h.y + h.h / 2);
		await Bun.sleep(256);
		return true;
	}
	async shot(name: string) { if (keep) await this.p.shot(join(keep, `${++shots}-${this.who}-${name}.png`)); }
}
export async function signIn(s: Screen, user: string, hs: string) {
	await s.click('Server') || await s.click(/matrix\.aza\.network/);
	await s.p.press('Meta+a');
	await s.p.type(hs);
	await s.p.press('Enter');
	await s.sees(/[Pp]assword/, 16384);
	await Bun.sleep(256);
	await s.p.type(user);
	await s.p.press('Enter');
	await s.p.type(PASSWORD);
	await s.p.press('Enter');
}
